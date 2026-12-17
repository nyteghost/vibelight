#include "streaming/networktestrequest.h"
#include "settings/mousecapturestore.h"
#include "systemproperties.h"
#include "utils.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QClipboard>
#include <QStringList>
#include <QLibraryInfo>
#include <QSettings>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QProcess>
#include <QHostAddress>
#include <QUdpSocket>
#include <QNetworkDatagram>
#include <QTimer>
#include "backend/ps5discoverypolicy.h"
#include <QSysInfo>
#include <QUrl>
#include <QUrlQuery>

#include "path.h"

#ifdef Q_OS_LINUX
#include "streaming/gr10recovery.h"
#endif

#include "streaming/session.h"
#include "streaming/streamutils.h"
#include "streaming/vrrratepolicy.h"

#ifdef Q_OS_DARWIN
#include "streaming/video/ffmpeg-renderers/macdisplaytiming.h"
#endif
#include "streaming/vibelight_logic.h"

#ifdef Q_OS_WIN32
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#endif

class SystemPropertyQueryThread : public QThread
{
public:
    SystemPropertyQueryThread(SystemProperties* properties)
        : QThread(properties), m_Properties(properties)
    {
        setObjectName("System Properties Async Query Thread");
    }

private:
    void run() override
    {
        bool hasHardwareAcceleration;
        bool rendererAlwaysFullScreen;
        bool supportsHdr;
        QSize maximumResolution;

        Session::getDecoderInfo(m_Properties->testWindow, hasHardwareAcceleration, rendererAlwaysFullScreen, supportsHdr, maximumResolution);

        // Propagate the decoder properties to the SystemProperties singleton and emit any change signals on the main thread
        QMetaObject::invokeMethod(m_Properties, "updateDecoderProperties",
                                  Qt::QueuedConnection,
                                  Q_ARG(bool, hasHardwareAcceleration),
                                  Q_ARG(bool, rendererAlwaysFullScreen),
                                  Q_ARG(QSize, maximumResolution),
                                  Q_ARG(bool, supportsHdr));
    }

private:
    SystemProperties* m_Properties;
};

SystemProperties::BenqGr10State SystemProperties::benqGr10State()
{
#ifdef Q_OS_LINUX
    const QDir usb(QStringLiteral("/sys/bus/usb/devices"));
    for (const QString& name : usb.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (name.contains(':')) {
            continue; // USB interface, not the device descriptor
        }
        const QDir device(usb.filePath(name));
        QFile vendor(device.filePath(QStringLiteral("idVendor")));
        QFile product(device.filePath(QStringLiteral("idProduct")));
        if (vendor.open(QIODevice::ReadOnly) && vendor.readAll().trimmed() == "04a5" &&
                product.open(QIODevice::ReadOnly) && product.readAll().trimmed() == "b103") {
            return Gr10Recovery::deviceAccess() == 1 ? Gr10Ready : Gr10Unavailable;
        }
    }
#endif
    return Gr10Absent;
}

bool SystemProperties::supportsSteamPerformanceOverlayWarning()
{
#if defined(Q_OS_LINUX) && defined(MOONLIGHT_FLATPAK_BUILD)
    if (QGuiApplication::platformName() != QStringLiteral("xcb") ||
            qgetenv("SteamOS") != "1" ||
            qgetenv("XDG_CURRENT_DESKTOP") != "gamescope" ||
            qgetenv("XDG_SESSION_DESKTOP") != "gamescope") {
        return false;
    }

    const QFileInfo config(qEnvironmentVariable("MANGOHUD_CONFIGFILE"));
    return config.isFile() && config.isReadable() && config.size() > 0;
#else
    return false;
#endif
}

SystemProperties::SystemProperties()
{
    versionString = QString(VERSION_STR);
#ifdef BUILD_COMMIT
    buildString = QString("%1 (%2)").arg(VERSION_STR, BUILD_COMMIT);
#else
    buildString = versionString;
#endif
    hasDesktopEnvironment = WMUtils::isRunningDesktopEnvironment();
    isRunningWayland = WMUtils::isRunningWayland();
    isRunningXWayland = isRunningWayland && QGuiApplication::platformName() == "xcb";
#ifdef Q_OS_LINUX
    isGamescopeSession = !qEnvironmentVariableIsEmpty("GAMESCOPE_WAYLAND_DISPLAY") ||
                         !qEnvironmentVariableIsEmpty("GAMESCOPE_XWAYLAND_DISPLAY") ||
                         qgetenv("XDG_CURRENT_DESKTOP").toLower().split(':').contains("gamescope");
#endif
    usesMaterial3Theme = QLibraryInfo::version() >= QVersionNumber(6, 5, 0);

#ifdef Q_OS_DARWIN
    isDarwin = true;
#else
    isDarwin = false;
#endif

    QString nativeArch = QSysInfo::currentCpuArchitecture();

#ifdef Q_OS_WIN32
    {
        USHORT processArch, machineArch;

        // Use IsWow64Process2() because it doesn't lie on ARM64
        if (IsWow64Process2(GetCurrentProcess(), &processArch, &machineArch)) {
            switch (machineArch) {
            case IMAGE_FILE_MACHINE_I386:
                nativeArch = "i386";
                break;
            case IMAGE_FILE_MACHINE_AMD64:
                nativeArch = "x86_64";
                break;
            case IMAGE_FILE_MACHINE_ARM64:
                nativeArch = "arm64";
                break;
            }
        }

        isWow64 = nativeArch != QSysInfo::buildCpuArchitecture();
    }
#else
    isWow64 = false;
#endif

    if (nativeArch == "i386") {
        friendlyNativeArchName = "x86";
    }
    else if (nativeArch == "x86_64") {
        friendlyNativeArchName = "x64";
    }
    else {
        friendlyNativeArchName = nativeArch.toUpper();
    }

    // Assume we can probably launch a browser if we're in a GUI environment
    hasBrowser = hasDesktopEnvironment;

#ifdef HAVE_DISCORD
    hasDiscordIntegration = true;
#else
    hasDiscordIntegration = false;
#endif

    // PyroWave uses Vulkan decoding with each platform's GPU surface renderer.
#if defined(HAVE_PYROWAVE) && (defined(Q_OS_WIN32) || defined(Q_OS_LINUX) || defined(Q_OS_DARWIN))
    hasPyroWave = true;
#else
    hasPyroWave = false;
#endif

    // These will be queried asynchronously to avoid blocking the UI
    hasHardwareAcceleration = true;
    rendererAlwaysFullScreen = false;
    supportsHdr = true;
    maximumResolution = QSize(0, 0);
}

SystemProperties::~SystemProperties()
{
    waitForAsyncLoad();
}

void SystemProperties::updateDecoderProperties(bool hasHardwareAcceleration, bool rendererAlwaysFullScreen, QSize maximumResolution, bool supportsHdr)
{
    SDL_assert(testWindow);

    if (hasHardwareAcceleration != this->hasHardwareAcceleration) {
        this->hasHardwareAcceleration = hasHardwareAcceleration;
        emit hasHardwareAccelerationChanged();
    }

    if (rendererAlwaysFullScreen != this->rendererAlwaysFullScreen) {
        this->rendererAlwaysFullScreen = rendererAlwaysFullScreen;
        emit rendererAlwaysFullScreenChanged();
    }

    if (maximumResolution != this->maximumResolution) {
        this->maximumResolution = maximumResolution;
        emit maximumResolutionChanged();
    }

    if (supportsHdr != this->supportsHdr) {
        this->supportsHdr = supportsHdr;
        emit supportsHdrChanged();
    }

    SDL_DestroyWindow(testWindow);
    testWindow = nullptr;
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

QRect SystemProperties::getNativeResolution(int displayIndex)
{
    // Returns default constructed QRect if out of bounds
    return monitorNativeResolutions.value(displayIndex);
}

QRect SystemProperties::getSafeAreaResolution(int displayIndex)
{
    // Returns default constructed QRect if out of bounds
    return monitorSafeAreaResolutions.value(displayIndex);
}

int SystemProperties::getRefreshRate(int displayIndex)
{
    // Returns 0 if out of bounds
    return monitorRefreshRates.value(displayIndex);
}

void SystemProperties::startAsyncLoad()
{
    if (systemPropertyQueryThread) {
        // Already started/completed
        return;
    }

    // This isn't actually asynchronous (due to the need to synchronize with
    // SdlGamepadKeyNavigation), but we don't query it in the constructor
    // because it's expensive.
    unmappedGamepads = SdlInputHandler::getUnmappedGamepads();
    if (!unmappedGamepads.isEmpty()) {
        emit unmappedGamepadsChanged();
    }

    // We initialize the video subsystem and test window on the main thread
    // because some platforms (macOS) do not support window creation on
    // non-main threads.
    if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "SDL_InitSubSystem(SDL_INIT_VIDEO) failed: %s",
                     SDL_GetError());
        return;
    }

    testWindow = StreamUtils::createTestWindow();
    if (!testWindow) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "Failed to create window for hardware decode test: %s",
                     SDL_GetError());
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        return;
    }

    // Update display related attributes (max FPS, native resolution, etc).
    //
    // NB: SDL3 will forcefully refresh displays when a window is created,
    // so we place this after the window creation to ensure we don't pay
    // the penalty for mode enumeration twice.
    refreshDisplays();

    systemPropertyQueryThread = new SystemPropertyQueryThread(this);
    systemPropertyQueryThread->start();
}

void SystemProperties::waitForAsyncLoad()
{
    if (systemPropertyQueryThread) {
        systemPropertyQueryThread->wait();
    }
}

void SystemProperties::refreshDisplays()
{
    if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "SDL_InitSubSystem(SDL_INIT_VIDEO) failed: %s",
                     SDL_GetError());
        return;
    }

    monitorNativeResolutions.clear();
    monitorSafeAreaResolutions.clear();
    monitorRefreshRates.clear();

    SDL_DisplayMode bestMode;
    for (int displayIndex = 0; displayIndex < SDL_GetNumVideoDisplays(); displayIndex++) {
        SDL_DisplayMode desktopMode;
        SDL_Rect safeArea;

        if (StreamUtils::getNativeDesktopMode(displayIndex, &desktopMode, &safeArea)) {
            if (desktopMode.w <= 8192 && desktopMode.h <= 8192) {
                // Keep these lists compact because their QML consumers iterate until
                // the first empty entry. Inserting by SDL display index is invalid if
                // an earlier display was skipped (for example, a >8K virtual display).
                monitorNativeResolutions.append(QRect(0, 0, desktopMode.w, desktopMode.h));
                monitorSafeAreaResolutions.append(QRect(0, 0, safeArea.w, safeArea.h));
            }
            else {
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                            "Skipping resolution over 8K: %dx%d",
                            desktopMode.w, desktopMode.h);
            }

            // Start at desktop mode and work our way up
            bestMode = desktopMode;
            int numDisplayModes = SDL_GetNumDisplayModes(displayIndex);
            for (int i = 0; i < numDisplayModes; i++) {
                SDL_DisplayMode mode;
                if (SDL_GetDisplayMode(displayIndex, i, &mode) == 0) {
                    if (mode.w == desktopMode.w && mode.h == desktopMode.h) {
                        if (mode.refresh_rate > bestMode.refresh_rate) {
                            bestMode = mode;
                        }
                    }
                }
            }

#ifdef Q_OS_DARWIN
            const auto nativeTiming = queryMacDisplayTimingForDisplay(displayIndex);
            if (nativeTiming.hasValidTiming()) {
                bestMode.refresh_rate = nativeTiming.maximumFramesPerSecond;
            }
#endif

            // Try to normalize values around our our standard refresh rates.
            // Some displays/OSes report values that are slightly off.
            if (bestMode.refresh_rate >= 58 && bestMode.refresh_rate <= 62) {
                monitorRefreshRates.append(60);
            }
            else if (bestMode.refresh_rate >= 28 && bestMode.refresh_rate <= 32) {
                monitorRefreshRates.append(30);
            }
            else {
                monitorRefreshRates.append(bestMode.refresh_rate);
            }
        }
    }

    SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

// The warnings, errors and feature lines (clipboard, file drop) from the newest log, newest last.
static QString recentProblemLines(int maxLines)
{
    QDir logDir(Path::getLogDir());
    QFileInfoList logs = logDir.entryInfoList(QStringList("Moonlight-*.log"), QDir::Files, QDir::Time);
    if (logs.isEmpty()) {
        return QString();
    }

    QFile log(logs.first().absoluteFilePath());
    if (!log.open(QIODevice::ReadOnly)) {
        return QString();
    }
    const qint64 maxBytes = 1024 * 1024;
    if (log.size() > maxBytes) {
        log.seek(log.size() - maxBytes);
        log.readLine();
    }

    QStringList matches;
    while (!log.atEnd()) {
        const QString line = QString::fromUtf8(log.readLine()).trimmed();
        if (line.contains("[clipboard]") || line.contains("[file]") ||
                line.contains("warn", Qt::CaseInsensitive) || line.contains("error", Qt::CaseInsensitive) ||
                line.contains("fail", Qt::CaseInsensitive)) {
            matches << line;
            if (matches.size() > maxLines) {
                matches.removeFirst();
            }
        }
    }
    return matches.join('\n');
}

bool SystemProperties::copyRecentProblems()
{
    const QString text = "Vibelight " + buildString + " on " + QSysInfo::prettyProductName() + "\n" + recentProblemLines(80);
    QGuiApplication::clipboard()->setText(text);
    return true;
}

QString SystemProperties::saveDiagnostics()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (dir.isEmpty()) {
        dir = QDir::homePath();
    }
    QDir().mkpath(dir);

    QString path = QDir(dir).filePath(
        QString("Vibelight-diagnostics-%1.txt").arg(QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss")));
    QFile out(path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return QString();
    }

    QTextStream stream(&out);
    stream << "Vibelight diagnostics\n";
    stream << "Created: " << QDateTime::currentDateTime().toString(Qt::ISODate) << "\n\n";
    stream << "Version: " << buildString << "\n";
    stream << "Qt runtime: " << qVersion() << "\n";
    stream << "OS: " << QSysInfo::prettyProductName() << " (kernel " << QSysInfo::kernelVersion() << ")\n";
    stream << "CPU architecture: " << QSysInfo::currentCpuArchitecture() << " (native: " << friendlyNativeArchName << ")\n";
    stream << "Running under WOW64: " << (isWow64 ? "yes" : "no") << "\n";
    stream << "Portable mode: " << (QFile::exists(QDir::currentPath() + "/portable.dat") ? "yes" : "no") << "\n";
    stream << "Wayland: " << (isRunningWayland ? "yes" : "no") << "\n";
    stream << "Hardware acceleration: " << (hasHardwareAcceleration ? "yes" : "no") << "\n";
    stream << "HDR supported: " << (supportsHdr ? "yes" : "no") << "\n";
    stream << "Maximum resolution: " << maximumResolution.width() << "x" << maximumResolution.height() << "\n";
    stream << "Unmapped gamepads: " << (unmappedGamepads.isEmpty() ? QString("none") : unmappedGamepads) << "\n";

    // Vibelight settings (keys and values only, nothing secret is stored under these)
    stream << "\n---- Vibelight settings ----\n";
    {
        QSettings settings;
        settings.beginGroup("vibelight");
        const QStringList keys = settings.allKeys();
        for (const QString& key : keys) {
            stream << key << " = " << settings.value(key).toString() << "\n";
        }
        settings.endGroup();
    }

    stream << "\n---- Recent problems (warnings, errors, clipboard and file lines) ----\n";
    stream << recentProblemLines(80) << "\n";

    // The newest log is the one for this run. Only the end is included to keep the file small.
    QDir logDir(Path::getLogDir());
    QFileInfoList logs = logDir.entryInfoList(QStringList("Moonlight-*.log"), QDir::Files, QDir::Time);
    stream << "\n---- Latest log: " << (logs.isEmpty() ? QString("none found") : logs.first().fileName()) << " ----\n";
    if (!logs.isEmpty()) {
        QFile log(logs.first().absoluteFilePath());
        if (log.open(QIODevice::ReadOnly)) {
            const qint64 maxBytes = 512 * 1024;
            if (log.size() > maxBytes) {
                log.seek(log.size() - maxBytes);
                log.readLine(); // drop the partial first line
                stream << "[... earlier output omitted ...]\n";
            }
            stream << QString::fromUtf8(log.readAll());
        }
    }

    stream.flush();
    out.close();

    QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    return QDir::toNativeSeparators(path);
}

void SystemProperties::openLogFolder()
{
    QDesktopServices::openUrl(QUrl::fromLocalFile(Path::getLogDir()));
}

QString SystemProperties::whatsNewText()
{
    QFile file(":/whatsnew.txt");
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return QString();
    }
    return QString::fromUtf8(file.readAll()).trimmed();
}

QStringList SystemProperties::shortcutMenuHotkeyChoices()
{
    QStringList choices;
    for (const char* p = vibelight::menuHotkeyChoices(); *p != '\0'; p++) {
        choices << QString(QChar(*p));
    }
    return choices;
}

QString SystemProperties::shortcutMenuHotkey()
{
    QSettings settings;
    return QString(QChar(vibelight::sanitizeMenuHotkey(
                             settings.value("vibelight/menuHotkey", "H").toString().toStdString())));
}

void SystemProperties::setShortcutMenuHotkey(const QString& letter)
{
    QSettings settings;
    settings.setValue("vibelight/menuHotkey",
                      QString(QChar(vibelight::sanitizeMenuHotkey(letter.toStdString()))));
}

bool SystemProperties::shortcutMenuAutoHide()
{
    return QSettings().value("vibelight/menuAutoHide", true).toBool();
}

void SystemProperties::setShortcutMenuAutoHide(bool hide)
{
    QSettings().setValue("vibelight/menuAutoHide", hide);
}

bool SystemProperties::clipboardAutoSync()
{
    return QSettings().value("vibelight/clipboardAutoSync", false).toBool();
}

bool SystemProperties::keepMouseUnlocked()
{
    QSettings settings;
    return vibelight::readKeepMouseUnlocked(settings);
}

void SystemProperties::setKeepMouseUnlocked(bool enabled)
{
    QSettings settings;
    vibelight::saveKeepMouseUnlocked(settings, enabled);
}

void SystemProperties::setClipboardAutoSync(bool enabled)
{
    QSettings().setValue("vibelight/clipboardAutoSync", enabled);
}

bool SystemProperties::bitrateLocked()
{
    return QSettings().value("vibelight/bitrateLocked", false).toBool();
}

void SystemProperties::setBitrateLocked(bool locked)
{
    QSettings().setValue("vibelight/bitrateLocked", locked);
}

bool SystemProperties::autoBitrate()
{
    return QSettings().value("vibelight/autoBitrate", false).toBool();
}

void SystemProperties::setAutoBitrate(bool enabled)
{
    QSettings().setValue("vibelight/autoBitrate", enabled);
}

int SystemProperties::autoBitrateNotificationPosition()
{
    return QSettings().value("vibelight/autoBitrateNotificationPosition", 0).toInt() == 1 ? 1 : 0;
}

void SystemProperties::setAutoBitrateNotificationPosition(int position)
{
    QSettings().setValue("vibelight/autoBitrateNotificationPosition", position == 1 ? 1 : 0);
}

bool SystemProperties::idleDisconnectEnabled()
{
    return QSettings().value("vibelight/idleDisconnectEnabled", true).toBool();
}

void SystemProperties::setIdleDisconnectEnabled(bool enabled)
{
    QSettings().setValue("vibelight/idleDisconnectEnabled", enabled);
}

QString SystemProperties::downloadFolder()
{
    const QString downloads = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    const QString fallback = QDir(downloads.isEmpty() ? QDir::homePath() + "/Downloads" : downloads)
                                 .filePath("Vibelight");
    const QString configured = QSettings().value("vibelight/downloadFolder").toString();
    return configured.isEmpty() ? fallback : configured;
}

bool SystemProperties::setDownloadFolder(const QString& folder)
{
    const QString clean = QDir::cleanPath(folder.trimmed());
    if (clean.isEmpty() || !QDir::isAbsolutePath(clean) ||
        !QDir().mkpath(clean) || !QFileInfo(clean).isWritable()) {
        return false;
    }
    QSettings().setValue("vibelight/downloadFolder", clean);
    return true;
}

bool SystemProperties::openDownloadFolder()
{
    const QString folder = downloadFolder();
    return QDir().mkpath(folder) && QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
}

QString SystemProperties::remotePlayClientPath() const
{
    return QSettings().value(QStringLiteral("vibelight/remotePlayClientPath")).toString();
}

QString SystemProperties::launchRemotePlayClient(const QString& executable)
{
    // This is an explicit local-user action, not a host-supplied application.
    // No automatic search, downloads, shell command, or arbitrary arguments.
    const QFileInfo selected(executable.trimmed());
    if (!selected.isAbsolute() || !selected.isFile() || !selected.isExecutable())
        return tr("Select the full path to an installed chiaki-ng executable.");
    const QString program = selected.canonicalFilePath();
    const QFileInfo actual(program);
    if (program.isEmpty() || !actual.isFile() || !actual.isExecutable())
        return tr("The selected executable is unavailable.");
    const QString name = actual.fileName().toLower();
#ifdef Q_OS_WIN
    if (name != QStringLiteral("chiaki.exe") && name != QStringLiteral("chiaki-ng.exe"))
        return tr("Select chiaki.exe or chiaki-ng.exe from your trusted installation.");
    if (program.startsWith(QStringLiteral("//")) || program.startsWith(QStringLiteral("\\\\")))
        return tr("Use a local installation, not a network executable.");
#elif defined(Q_OS_LINUX)
    if (name != QStringLiteral("chiaki") && name != QStringLiteral("chiaki-ng") &&
        !(name.startsWith(QStringLiteral("chiaki")) && name.endsWith(QStringLiteral(".appimage"))))
        return tr("Select an installed chiaki-ng binary or trusted chiaki AppImage.");
#else
    return tr("The external Remote Play launcher is currently supported on Windows and Linux.");
#endif
    if (!QProcess::startDetached(program, QStringList{}, actual.absolutePath()))
        return tr("Could not launch the external Remote Play client.");
    QSettings().setValue(QStringLiteral("vibelight/remotePlayClientPath"), program);
    return {};
}

void SystemProperties::cancelPs5Check()
{
    if (!m_Ps5CheckSocket) return;
    auto* socket = m_Ps5CheckSocket;
    m_Ps5CheckSocket = nullptr;
    socket->close();
    socket->deleteLater();
}

QString SystemProperties::checkPs5Address(const QString& address)
{
    // Explicit unicast only. Never broadcast on the user's work network,
    // resolve hostnames, scan ranges, wake a console, or send credentials.
    if (m_Ps5CheckSocket) return tr("A console check is already running.");
    QHostAddress target(address.trimmed());
    if (target.protocol() != QAbstractSocket::IPv4Protocol ||
        !(target.isInSubnet(QHostAddress("10.0.0.0"), 8) ||
          target.isInSubnet(QHostAddress("172.16.0.0"), 12) ||
          target.isInSubnet(QHostAddress("192.168.0.0"), 16) ||
          target.isInSubnet(QHostAddress("100.64.0.0"), 10)))
        return tr("Enter your own console's private IPv4 address on an authorized network.");

    auto* socket = new QUdpSocket(this);
    bool bound = false;
    for (quint16 port = 9303; port <= 9319 && !bound; ++port)
        bound = socket->bind(QHostAddress::AnyIPv4, port, QAbstractSocket::DontShareAddress);
    if (!bound) bound = socket->bind(QHostAddress::AnyIPv4, 0, QAbstractSocket::DontShareAddress);
    if (!bound) {
        socket->deleteLater();
        return tr("Could not open a local UDP socket.");
    }
    m_Ps5CheckSocket = socket;
    const auto finish = [this, socket](const QString& message) {
        if (m_Ps5CheckSocket != socket) return;
        cancelPs5Check();
        emit ps5CheckCompleted(message);
    };
    // Use protocol fields only (independent implementation, not Chiaki code).
    QByteArray query("SRCH * HTTP/1.1\ndevice-discovery-protocol-version:00030010\n");
    query.append('\0');
    connect(socket, &QUdpSocket::readyRead, this, [socket, target, finish, seen = 0]() mutable {
        while (socket->hasPendingDatagrams()) {
            const auto size = socket->pendingDatagramSize();
            const auto datagram = socket->receiveDatagram(2048);
            if (++seen > 128) {
                finish(tr("Too many UDP responses; console check stopped."));
                return;
            }
            if (size < 1 || size > 2048 || datagram.senderAddress() != target) continue;
            const QByteArray payload = datagram.data();
            const auto state = vibelight::parsePs5Discovery(
                std::string_view(payload.constData(), size_t(payload.size())));
            if (state == vibelight::Ps5DiscoveryState::Ready) {
                finish(tr("A device at that address reports PS5 ready (unverified discovery response). Pair in chiaki-ng to authenticate."));
                return;
            }
            if (state == vibelight::Ps5DiscoveryState::Standby) {
                finish(tr("A device at that address reports PS5 standby (unverified discovery response). No wake command was sent."));
                return;
            }
        }
    });
    if (socket->writeDatagram(query, target, 9302) != query.size()) {
        cancelPs5Check();
        return tr("Could not send the console status request.");
    }
    QTimer::singleShot(2500, socket, [finish, this, socket] {
        if (m_Ps5CheckSocket == socket)
            finish(tr("No matching PS5 response. Check its address, network and Remote Play settings; no response does not prove it is off."));
    });
    return {};
}

QString SystemProperties::problemReportUrl()
{
    QString body;
    body += "**What happened?**\n\n\n";
    body += "**What did you expect to happen?**\n\n\n";
    body += "**Steps to reproduce**\n\n\n";
    body += "---\n";
    body += "Please drag the diagnostics file Vibelight just saved into this issue.\n\n";
    body += "- Version: " + buildString + "\n";
    body += "- OS: " + QSysInfo::prettyProductName() + "\n";
    body += "- CPU architecture: " + QSysInfo::currentCpuArchitecture() + "\n";
    body += QString("- Hardware acceleration: %1\n").arg(hasHardwareAcceleration ? "yes" : "no");
    body += QString("- Portable mode: %1\n").arg(QFile::exists(QDir::currentPath() + "/portable.dat") ? "yes" : "no");

    QUrl url("https://github.com/nyteghost/vibelight/issues/new");
    QUrlQuery query;
    query.addQueryItem("title", "Problem: ");
    query.addQueryItem("body", body);
    url.setQuery(query);
    return url.toString(QUrl::FullyEncoded);
}

QString SystemProperties::differencesText()
{
    QFile file(":/differences.txt");
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return QString();
    }
    return QString::fromUtf8(file.readAll()).trimmed();
}

bool SystemProperties::shouldShowWhatsNew()
{
    if (whatsNewText().isEmpty()) {
        return false;
    }
    QSettings settings;
    return settings.value("vibelight/lastSeenVersion").toString() != versionString;
}

void SystemProperties::markWhatsNewSeen()
{
    QSettings settings;
    settings.setValue("vibelight/lastSeenVersion", versionString);
}

int SystemProperties::suggestedBitrateKbps()
{
    QSettings settings;
    return settings.value("vibelight/suggestedBitrateKbps", 0).toInt();
}

bool SystemProperties::networkTestQueued()
{
    return vibelight::networkTestQueued();
}

void SystemProperties::queueNetworkTest(bool queued)
{
    vibelight::queueNetworkTest(queued);
}
