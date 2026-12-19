// Headless ImGui and the real SDR++ tuning path, with no USB or SDR hardware.
#include "morfeus/controller.h"
#include "morfeus/panel.h"
#include <core.h>
#include <gui/gui.h>
#include <signal_path/signal_path.h>
#include <atomic>
#include <cstdlib>
#include <iostream>

using namespace std::chrono_literals;
#define CHECK(expr) do { if (!(expr)) { std::cerr << __LINE__ << " failed: " #expr << '\n'; std::abort(); } } while (false)

static std::atomic<uint64_t> frequency{100000000};
static std::atomic<int> writes{0}, reads{0}, errorHz{0};
static double hardware = 0;
static ConfigManager config;

namespace morfeus {
    struct FakeDevice : Transport {
        std::vector<std::string> enumerate() override { return {"test"}; }
        void open(const std::string&) override {}
        void close() override {}
        Reply exchange(const Request& request) override {
            if (request[1] == 0x77) {
                CHECK(request[2] == 0x81);
                uint64_t lo = 0;
                for (int i = 3; i < 11; ++i) { lo = lo * 256 + request[i]; }
                frequency = lo + errorHz.load();
                ++writes;
                return {};
            }
            Reply r{0x72, request[2]};
            uint64_t value = request[2] == 0x81 ? frequency.load() : 0;
            for (int i = 0; i < 8; ++i) { r[9 - i] = (unsigned char)(value >> (8*i)); }
            ++reads;
            return r;
        }
    };
    std::unique_ptr<Transport> makeHidTransport() { return std::make_unique<FakeDevice>(); }
}

static void frame(const char* click = nullptr) {
    ImGui::NewFrame();
    ImGui::SetNextWindowSize(ImVec2(350, 700));
    ImGui::Begin("Radio test");
    ImGui::SetNextItemOpen(true);
    morfeus::draw("Radio", config);
    if (click) {
        ImGui::PushID("Radio");
        ImGui::ActivateItem(ImGui::GetID(click));
        ImGui::PopID();
    }
    ImGui::End();
    ImGui::EndFrame();
}

static void track() {
    frame("Track this VFO");
    frame();
}

static void tick() {
    gui::mainWindow.onTuningUpdate.emit(gui::waterfall.getCenterFrequency());
}

static void checkLO(uint64_t hz) {
    for (int i = 0; i < 200 && frequency != hz; ++i) { std::this_thread::sleep_for(5ms); }
    CHECK(frequency == hz);
}

static void checkReceiver(double hz) {
    for (int i = 0; i < 200 && hardware != hz; ++i) {
        std::this_thread::sleep_for(5ms);
        tick();
    }
    CHECK(hardware == hz);
}

int main() {
    core::args.defineAll();
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(900, 900);
    io.Fonts->Build();
    gui::waterfall.setFullWaterfallUpdate(false);
    gui::waterfall.setBandwidth(2e6);
    gui::waterfall.setViewBandwidth(2e6);
    static dsp::stream<dsp::complex_t> input;
    sigpath::iqFrontEnd.init(&input, 2e6, false, 1, false, 1024, 20, IQFrontEnd::NUTTALL,
                             MainWindow::acquireFFTBuffer, MainWindow::releaseFFTBuffer, nullptr);
    auto& sources = sigpath::sourceManager;
    SourceManager::SourceHandler source{};
    source.stream = &input;
    source.selectHandler = source.deselectHandler = [](void*) {};
    source.tuneHandler = [](double hz, void*) {
        CHECK(hz < 1800e6); // No transient 5 GHz request to the physical SDR.
        hardware = hz;
    };
    sources.registerSource("RTL-SDR", &source);
    sources.registerSource("RX888", &source);
    sources.selectSource("RTL-SDR");
    auto readMode = [](int code, void*, void* out, void* ctx) {
        CHECK(code == 1); // No changes to direct sampling, antenna, bias etc.
        struct Response { char request[4096]; char response[32768]; bool ok; };
        auto* result = (Response*)out;
        std::snprintf(result->response, sizeof(result->response), "%s", ((std::string*)ctx)->c_str());
        result->ok = true;
    };
    std::string rtl = R"({"mode":"Disabled","devices":[]})";
    std::string rx = R"({"mode":"HF","adcClockMHz":128})";
    core::modComManager.registerInterface("rtl_sdr_source", "rtl_sdr_source.control.v1", readMode, &rtl);
    core::modComManager.registerInterface("rx888_source", "rx888_source.control.v1", readMode, &rx);
    auto* vfo = sigpath::vfoManager.createVFO("Radio", ImGui::WaterfallVFO::REF_CENTER, 0, 12000, 50000, 1000, 50000, false);
    gui::waterfall.selectFirstVFO();
    tuner::centerTuning("Radio", 101e6);
    frame();
    for (int i = 0; i < 200 && reads < 4; ++i) { std::this_thread::sleep_for(5ms); }
    CHECK(reads >= 4 && writes == 0);
    sources.setTuningOffset(1000);
    track();
    CHECK(hardware == 101001000);
    sources.setTuningOffset(0);
    track();
    CHECK(!sources.claimTuning(&source, "RTL-SDR"));
    CHECK(hardware == 101e6 && writes == 0);

    // Move the dial with the Radio panel entirely hidden.
    tuner::normalTuning("Radio", 5e9);
    tick();
    CHECK(hardware == 270e6 && vfo->getOffset() == 0);
    CHECK(gui::freqSelect.frequency == 5000000000ULL && gui::waterfall.getCenterFrequency() == 5e9);
    checkLO(4730000000ULL);
    vfo->setOffset(12500);
    tick();
    std::this_thread::sleep_for(250ms);
    tick();
    CHECK(hardware == 270e6 && vfo->getOffset() == 12500 && writes == 1);
    checkLO(4730000000ULL);
    tuner::centerTuning("Radio", 100e6);
    tick();
    CHECK(hardware == 100e6 && writes == 1);
    morfeus::release("Radio");

    // Reproduce a locked USB carrier in an old IF view, then let the mixer
    // round the requested 2,103,678,000 Hz up by one synthesizer step.
    rtl = R"({"mode":"Disabled","deviceId":"id","devices":[{"id":"id","label":"RTL-SDR V4"}]})";
    config.conf["moRFeus"]["RTL-SDR"]["V4"]["alwaysMix"] = true;
    std::this_thread::sleep_for(550ms);
    gui::waterfall.setBandwidth(2.4e6);
    gui::waterfall.setViewBandwidth(2.4e6);
    vfo->setReference(ImGui::WaterfallVFO::REF_LOWER);
    vfo->setBandwidth(3720);
    tuner::centerTuning("Radio", 270958140);
    vfo->restoreFrequencyLock(true, 2373678000, gui::waterfall.getCenterFrequency());
    errorHz = 1;
    track();
    checkLO(2103678001);
    checkReceiver(269999999);
    CHECK(gui::waterfall.getCenterFrequency() == 2373678000 && gui::freqSelect.frequency == 2373678000);
    CHECK(vfo->getFrequencyLock() && vfo->getLockedFrequency() == 2373678000 && vfo->getOffset() == 0);
    CHECK(hardware + frequency == gui::waterfall.getCenterFrequency());
    CHECK(core::configManager.conf["frequency"] == 2373678000);

    tuner::normalTuning("Radio", 2408e6);
    tick();
    checkLO(2138000001);
    checkReceiver(269999999);
    CHECK(gui::waterfall.getCenterFrequency() == 2408e6 && gui::freqSelect.frequency == 2408e6);
    CHECK(vfo->getLockedFrequency() == 2408e6 && vfo->getOffset() == 0);
    gui::freqSelect.setFrequency(2408150000);
    tuner::normalTuning("Radio", gui::freqSelect.frequency);
    vfo->setFrequencyLock(true, gui::waterfall.getCenterFrequency());
    tick();
    std::this_thread::sleep_for(250ms);
    tick();
    CHECK(writes == 3 && frequency == 2138000001 && hardware == 269999999);
    CHECK(hardware + frequency + vfo->getOffset() == gui::freqSelect.frequency);

    // Panning moves the LO while the locked station stays on the same RF.
    gui::waterfall.setCenterFrequency(2408250000);
    sigpath::vfoManager.applyFrequencyLocks(gui::waterfall.getCenterFrequency());
    tick();
    checkLO(2138250001);
    checkReceiver(269999999);
    CHECK(gui::waterfall.getCenterFrequency() == 2408250000 && vfo->getOffset() == -100000);
    CHECK(gui::freqSelect.frequency == 2408150000);

    // A real mismatch disarms. Do not leave a multi-GHz lock in the IF view.
    errorHz = 100;
    tuner::centerTuning("Radio", 2412e6);
    vfo->setFrequencyLock(true, gui::waterfall.getCenterFrequency());
    tick();
    checkLO(2142000100);
    for (int i = 0; i < 200 && gui::waterfall.getCenterFrequency() != 270e6; ++i) {
        std::this_thread::sleep_for(5ms);
        tick();
    }
    CHECK(gui::waterfall.getCenterFrequency() == 270e6 && gui::freqSelect.frequency == 270e6);
    CHECK(vfo->getFrequencyLock() && vfo->getLockedFrequency() == 270e6 && vfo->getOffset() == 0);
    CHECK(core::configManager.conf["vfoLocks"]["Radio"]["frequency"] == 270e6);
    CHECK(sources.claimTuning(&source, "RTL-SDR"));
    sources.releaseTuning(&source);
    errorHz = 0;
    vfo->setFrequencyLock(false, 270e6);
    vfo->setReference(ImGui::WaterfallVFO::REF_CENTER);
    int before = reads;
    frame("Scan USB");
    frame();
    for (int i = 0; i < 200 && reads < before + 4; ++i) { std::this_thread::sleep_for(5ms); }
    CHECK(reads == before + 4 && writes == 5);

    sources.selectSource("RX888");
    tick();
    track();
    tuner::centerTuning("Radio", 5e9);
    tick();
    CHECK(hardware == 32e6);
    checkLO(4968000000ULL);
    morfeus::release("Radio");
    CHECK(gui::waterfall.getCenterFrequency() == 32e6);
    rx = R"({"mode":"VHF","adcClockMHz":128})";
    std::this_thread::sleep_for(550ms);
    track();
    tuner::centerTuning("Radio", 5e9);
    tick();
    CHECK(hardware == 270e6);
    checkLO(4730000000ULL);
    morfeus::release("Radio");
    CHECK(gui::waterfall.getCenterFrequency() == 270e6);

    // A user-selected 1270 MHz IF reproduces the 2.4 GHz mixer demo.
    config.conf["moRFeus"]["RTL-SDR"]["V4"]["ifHz"] = 1270e6;
    sources.selectSource("RTL-SDR");
    track();
    tuner::normalTuning("Radio", 2400e6);
    tick();
    checkLO(1130000000);
    CHECK(hardware == 1270e6 && gui::waterfall.getCenterFrequency() == 2400e6);
    tuner::normalTuning("Radio", 2408e6);
    tick();
    checkLO(1138000000);
    CHECK(hardware == 1270e6 && gui::waterfall.getCenterFrequency() == 2408e6);
    morfeus::shutdown();
    CHECK(gui::waterfall.getCenterFrequency() == 1270e6);
    sources.tune(110e6);
    CHECK(hardware == 110e6);
    sigpath::vfoManager.deleteVFO(vfo);
    sources.unregisterSource("RX888");
    sources.unregisterSource("RTL-SDR");
    ImGui::DestroyContext();
    std::cout << "Radio integration test passed\n";
}
