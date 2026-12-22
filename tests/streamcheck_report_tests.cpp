#include "streaming/threephase.h"
#include "streaming/automaticcheck.h"
#include "streaming/streamcheckreport.h"
#include <QJsonDocument>
#include <cassert>
#include <limits>

int main() {
    using namespace vibelight;
    assert(sanitizeCheckHost({}).value("status") == "unavailable");
    assert(sanitizeCheckHost({{"schema", 2}, {"status", "available"}}).value("status") == "unavailable");
    QJsonObject raw{{"schema", 1}, {"status", "available"}, {"host_version", "2.0.1-beta"},
        {"raw_log", "token=SECRET 192.0.2.1"}, {"hostname", "PRIVATE-HOME"},
        {"capture", QJsonObject{{"status", "observed"}, {"path", "linear_cpu_upload"},
            {"samples", 300}, {"cpu_submission_mean_us", 142.5}, {"age_seconds", -2},
            {"scope", "PRIVATE-UUID"}, {"error", "SECRET"}}}};
    const auto safe = sanitizeCheckHost(raw);
    const auto text = QJsonDocument(safe).toJson();
    assert(!text.contains("SECRET") && !text.contains("PRIVATE") && !text.contains("192.0.2.1"));
    assert(safe.value("capture").toObject().value("cpu_submission_mean_us").toDouble() == 142.5);
    assert(!safe.value("capture").toObject().contains("age_seconds"));
    raw["capture"] = QJsonObject{{"status", "observed"}, {"path", "https://PRIVATE-HOME/secret"}};
    assert(sanitizeCheckHost(raw).value("capture").toObject().value("status") == "unavailable");
    assert(!checkPrompt().contains("192."));

    const QJsonObject mode{{"codec","HEVC"},{"width",1920},{"height",1080},{"fps",60},
                           {"client_configured_bitrate_kbps",85000},{"secret","PRIVATE"}};
    auto sample = [&](AutomaticCheck& check, unsigned sec, bool manual=false) {
        return check.observe(sec * 1000, mode, {60*sec,sec,59*sec,0,59000ull*sec}, manual);
    };
    AutomaticCheck check;
    assert(!check.enabled());
    check.enable(true, true);
    assert(!check.enabled()); // Secondary windows never opt themselves in.
    check.enable(true, false);
    for (unsigned i=1;i<26;++i) assert(sample(check,i).isEmpty());
    auto result=sample(check,26);
    assert(result["collection_status"]=="passed");
    assert(result["elapsed_ms"].toInt()==10000);
    assert(result["measured"].toObject()["mean_decode_ms"].toDouble()==1);
    assert(!QJsonDocument(result).toJson().contains("PRIVATE"));
    for (unsigned i=27;i<65;++i) assert(sample(check,i).isEmpty());
    assert(check.finished());
    AutomaticCheck cancelled;
    cancelled.enable(true,false);
    for (unsigned i=1;i<=18;++i) sample(cancelled,i);
    cancelled.enable(false,false);
    assert(!cancelled.enabled());
    for (unsigned i=19;i<55;++i) assert(sample(cancelled,i).isEmpty());
    AutomaticCheck busy;
    busy.enable(true,false);
    for (unsigned i=1;i<=20;++i) sample(busy,i);
    assert(sample(busy,21,true).isEmpty());
    for (unsigned i=22;i<47;++i) assert(sample(busy,i).isEmpty());
    assert(sample(busy,47)["collection_status"]=="passed");
    AutomaticCheck changed;
    changed.enable(true,false);
    for (unsigned i=1;i<=18;++i) sample(changed,i);
    auto other=mode;
    other["width"]=1280;
    assert(changed.observe(19000,other,{1140,0,1100,0,0},false)["collection_status"]=="inconclusive");
    AutomaticCheck reset;
    reset.enable(true,false);
    for(unsigned i=1;i<=17;++i) sample(reset,i);
    assert(reset.observe(18000,mode,{1,0,1,0,0},false)["collection_status"]=="inconclusive");
    auto shortRun=AutomaticCheck();
    shortRun.enable(true,false);
    sample(shortRun,1);
    assert(shortRun.interrupt()["collection_status"]=="inconclusive");
    assert(shortRun.interrupt().isEmpty());
    result["host"]=raw;
    result["unexpected"]="SECRET";
    result["measured"]=QJsonObject{{"latest_rtt_ms","PRIVATE"},{"raw","SECRET"}};
    const auto clean=QJsonDocument(safeAutomaticReport(result)).toJson();
    assert(!clean.contains("SECRET") && !clean.contains("PRIVATE"));
    assert(safeAutomaticReport({}).isEmpty());

    raw["session"]=QJsonObject{{"status","observed"},{"host_processing_ms",4.1},
        {"stress_session","PRIVATE"},{"encoder","SECRET"},{"encode_call_mean_ms",1.3},
        {"encode_call_samples",135},{"sent_frames",-1}};
    result["host"]=raw;
    const auto saved=safeAutomaticReport(result);
    const auto session=saved.value("host").toObject().value("session").toObject();
    assert(session.value("host_processing_ms").toDouble()==4.1);
    assert(session.value("encode_call_mean_ms").toDouble()==1.3);
    assert(!session.contains("sent_frames") && !session.contains("stress_session") && !session.contains("encoder"));
    assert(saved==safeAutomaticReport(saved));
    assert(!QJsonDocument(saved).toJson().contains("PRIVATE"));
    AutomaticCheck stopped;
    stopped.enable(true,false);
    assert(stopped.interrupt()["collection_status"]=="inconclusive");
    AutomaticCheck wrapped;
    wrapped.enable(true,false);
    for (unsigned i=1; i<26; ++i)
        assert(wrapped.observe(0xffffe000u+i*1000,mode,{60*i,0,60*i,0,0},false).isEmpty());
    assert(wrapped.observe(0xffffe000u+26000,mode,{1560,0,1560,0,0},false)["collection_status"]=="passed");

    ThreePhase run;
    using Step = ThreePhase::Step;
    assert(!run.active() && !run.start(1));
    run.arm(0);
    // Nothing is recorded while armed, so reading instructions elsewhere is harmless.
    assert(!run.observeFocus(5, false));
    assert(!run.observeFocus(5000, false));
    assert(run.active());
    assert(run.start(5001));
    assert(!run.observeFocus(5002, false)); // stream -> menu, a fresh grace period
    assert(!run.observeFocus(5100, true));
    assert(!run.observeFocus(9000, true)); // menu remains focused
    assert(!run.observeFocus(9010, false));
    assert(!run.observeFocus(9259, false));
    assert(run.running());
    assert(run.observeFocus(9260, false));
    assert(!run.active() && QString(run.status()).contains("lost focus"));
    assert(run.savingPartial());
    run.exportFinished(true); // the reason stays visible after the save
    assert(QString(run.status()).contains("partial") && QString(run.status()).contains("lost focus"));
    assert(!run.savingPartial());
    run.arm(1);
    assert(run.tick(60001) == Step::Expired && !run.active());
    run.arm(2);
    assert(!run.start(60002));
    const quint32 t = 0xffffe000u;
    run.arm(0xffffff00u);
    assert(run.start(0xffffff01u));
    assert(!run.observeFocus(0xfffffff0u, false));
    assert(run.observeFocus(234, false)); // SDL tick wrap
    run.arm(t-500);
    assert(run.start(t));
    assert(!run.start(t+500));
    for (unsigned phase = 0; phase < 3; ++phase) {
        const auto now = t + 20000 * phase;
        assert(run.tick(now+4999) == Step::Wait);
        assert(run.tick(now+5000) == Step::Begin);
        assert(run.tick(now+6000) == Step::Wait);
        assert(run.tick(now+15000) == Step::End);
        assert(run.tick(now+15001) == Step::Wait);
        assert(run.tick(now+20000) == (phase==2 ? Step::Finish : Step::Advance));
    }
    assert(!run.active());
    assert(!run.observeFocus(0, false));
    assert(QString(run.status()).contains("Saving"));
    run.exportFinished(false);
    assert(QString(run.status()).contains("failed"));
    run.exportFinished(true); // unrelated later export
    assert(QString(run.status()).contains("failed"));
    run.arm(10);
    assert(run.start(15));
    assert(run.tick(17000)==Step::Interrupted);
    run.exportFinished(false);
    assert(QString(run.status()).contains("failed"));
    run.arm(20);
    run.cancel();
    assert(!run.start(21));
    assert(phaseSample(mode,mode,{100,0,100,0,1000},{100,0,100,0,1000},10000)["collection_status"]=="inconclusive");
    assert(phaseSample(mode,other,{},{600,0,600,0,1000},10000)["collection_status"]=="inconclusive");
    assert(phaseSample(mode,mode,{},{600,0,600,0,120000},10000)["collection_status"]=="passed");

    const QJsonArray one{QJsonObject{{"phase","idle_desktop"}}};
    const auto full = threePhaseReport("2026-12-18T20:45:18.632Z", one, nullptr);
    assert(full["collection_status"]=="requires_player_record" && !full.contains("stopped_reason"));
    assert(full.contains("host"));
    const auto partial = threePhaseReport("2026-12-18T20:45:18.632Z", one, "lost_focus");
    assert(partial["collection_status"]=="inconclusive" && partial["stopped_reason"]=="lost_focus");
    assert(partial["phases"].toArray().size()==1);
    assert(!partial.contains("host")); // the exporter asks the host for its version

    auto versioned = result;
    versioned["client_commit"] = "fab3baf";
    assert(safeAutomaticReport(versioned)["client_commit"]=="fab3baf");
    versioned["client_commit"] = "PRIVATE-HOME";
    assert(!safeAutomaticReport(versioned).contains("client_commit"));
}
