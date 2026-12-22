#include "settings/hostprofilestore.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QFile>
#include <cstdio>
#include <cstdlib>

#define CHECK(test) do { if (!(test)) { std::fprintf(stderr, "FAIL %d: %s\n", __LINE__, #test); std::exit(1); } } while (false)
int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir temporary;
    CHECK(temporary.isValid());
    const auto filename = temporary.filePath("profiles.ini");
    const QString hostA = "opaque/host A", hostB = "opaque/host B";
    QSettings settings(filename, QSettings::IniFormat);
    settings.setValue("width", 3840);
    settings.setValue("vibelight/monitor/" + hostA, "physical-display");
    vibelight::HostProfile profile{1920, 1080, 120, 40000, true};
    CHECK(!vibelight::readHostProfile(settings, hostA).exists);
    CHECK(vibelight::writeHostProfile(settings, hostA, profile, true));
    CHECK(!vibelight::readHostProfile(settings, hostB).exists);
    {
        QSettings reopened(filename, QSettings::IniFormat);
        const auto loaded = vibelight::readHostProfile(reopened, hostA);
        CHECK(loaded.exists && loaded.valid);
        CHECK(loaded.profile.fps == 120 && loaded.profile.bitrateKbps == 40000 && loaded.profile.adaptiveBitrate);
        CHECK(reopened.value("width").toInt() == 3840);
        CHECK(reopened.value("vibelight/monitor/" + hostA).toString() == "physical-display");
    }
    CHECK(vibelight::writeHostProfile(settings, hostB, {1280, 720, 30, 8000, false}, true));
    CHECK(vibelight::writeHostProfile(settings, hostA, profile, false));
    CHECK(!vibelight::readHostProfile(settings, hostA).exists);
    CHECK(vibelight::readHostProfile(settings, hostB).profile.width == 1280);
    CHECK(settings.value("vibelight/monitor/" + hostA).toString() == "physical-display");
    const auto previous = settings.value(vibelight::hostProfileKey(hostB));
    CHECK(!vibelight::writeHostProfile(settings, hostB, {1, 1080, 60, 10000, false}, true));
    CHECK(settings.value(vibelight::hostProfileKey(hostB)) == previous);
    for (const QByteArray& invalid : {QByteArray("broken"), QByteArray("[]"),
            QByteArray("{\"version\":2}"),
            QByteArray("{\"version\":1,\"width\":1920.5,\"height\":1080,\"fps\":60,\"bitrateKbps\":20000,\"adaptiveBitrate\":true}"),
            QByteArray("{\"version\":1,\"width\":1920,\"height\":1080,\"fps\":60,\"bitrateKbps\":20000,\"adaptiveBitrate\":\"true\"}")}) {
        settings.setValue(vibelight::hostProfileKey(hostA), invalid);
        const auto loaded = vibelight::readHostProfile(settings, hostA);
        CHECK(loaded.exists && !loaded.valid);
        CHECK(settings.value(vibelight::hostProfileKey(hostA)).toByteArray() == invalid);
    }
    CHECK(vibelight::hostProfileKey(hostA) != vibelight::hostProfileKey(hostB));
    CHECK(vibelight::hostProfileKey("").isEmpty());
    CHECK(vibelight::hostProfileKey(QString(257, 'a')).isEmpty());
    CHECK(!vibelight::writeHostProfile(settings, "", profile, true));
    QFile blocker(temporary.filePath("not-a-directory"));
    CHECK(blocker.open(QIODevice::WriteOnly));
    blocker.close();
    QSettings blocked(blocker.fileName() + "/profiles.ini", QSettings::IniFormat);
    CHECK(!vibelight::writeHostProfile(blocked, hostA, profile, true));
    CHECK(!blocked.contains(vibelight::hostProfileKey(hostA)));
    // The PC list summary shows the stored integer kbps as exact Mbps.
    CHECK(vibelight::profileBitrateMbpsText(20000) == "20");
    CHECK(vibelight::profileBitrateMbpsText(20001) == "20.001");
    CHECK(vibelight::profileBitrateMbpsText(12345) == "12.345");
    CHECK(vibelight::profileBitrateMbpsText(20500) == "20.5");
    CHECK(vibelight::profileBitrateMbpsText(500) == "0.5");
    CHECK(vibelight::profileBitrateMbpsText(999) == "0.999");
    CHECK(vibelight::profileBitrateMbpsText(149999) == "149.999");
    CHECK(vibelight::profileBitrateMbpsText(vibelight::MaxProfileBitrateKbps) == "150");
    // Presets change frame rate, color detail and VRR timing. Everything else stays.
    using vibelight::QualityPreset;
    const vibelight::HostProfile base{2560, 1440, 75, 85000, true};
    for (const auto& [refresh, expected] : {std::pair{0, 60}, {30, 60}, {60, 60}, {75, 75}, {120, 120}, {144, 120}}) {
        CHECK(vibelight::presetProfile(QualityPreset::Gaming, base, refresh).fps == expected);
        CHECK(vibelight::presetProfile(QualityPreset::Balanced, base, refresh).fps == 60);
        CHECK(vibelight::presetProfile(QualityPreset::Quality, base, refresh).fps == 60);
    }
    const auto gaming = vibelight::presetProfile(QualityPreset::Gaming, base, 120);
    const auto balanced = vibelight::presetProfile(QualityPreset::Balanced, base, 120);
    const auto quality = vibelight::presetProfile(QualityPreset::Quality, base, 120);
    CHECK(gaming.yuv444 == 0 && gaming.vrrMode == 2);
    CHECK(balanced.yuv444 == 0 && balanced.vrrMode == 1);
    CHECK(quality.yuv444 == 1 && quality.vrrMode == 0);
    CHECK(quality.width == 2560 && quality.height == 1440 && quality.bitrateKbps == 85000 && quality.adaptiveBitrate);

    // A profile saved before these settings existed inherits them, and saving it again adds nothing.
    const QByteArray old("{\"adaptiveBitrate\":true,\"bitrateKbps\":20000,\"fps\":60,\"height\":1080,\"version\":1,\"width\":1920}");
    settings.setValue(vibelight::hostProfileKey(hostA), old);
    auto loaded = vibelight::readHostProfile(settings, hostA);
    CHECK(loaded.valid && loaded.profile.yuv444 == -1 && loaded.profile.vrrMode == -1);
    CHECK(vibelight::writeHostProfile(settings, hostA, loaded.profile, true));
    CHECK(settings.value(vibelight::hostProfileKey(hostA)).toByteArray() == old);

    for (const auto& preset : {gaming, balanced, quality}) {
        CHECK(vibelight::writeHostProfile(settings, hostA, preset, true));
        loaded = vibelight::readHostProfile(settings, hostA);
        CHECK(loaded.valid && loaded.profile.yuv444 == preset.yuv444 && loaded.profile.vrrMode == preset.vrrMode);
    }
    for (const QByteArray& extra : {QByteArray("\"yuv444\":2"), QByteArray("\"yuv444\":true"),
            QByteArray("\"vrrMode\":3"), QByteArray("\"vrrMode\":\"1\""), QByteArray("\"vrrMode\":1.5"), QByteArray("\"vrrMode\":null")}) {
        settings.setValue(vibelight::hostProfileKey(hostA), QByteArray(old).replace("}", "," + extra + "}"));
        loaded = vibelight::readHostProfile(settings, hostA);
        CHECK(loaded.exists && !loaded.valid);
    }
    std::puts("All host-profile persistence tests passed");
}
