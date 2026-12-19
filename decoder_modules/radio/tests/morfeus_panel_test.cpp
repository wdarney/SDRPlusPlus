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
static std::atomic<int> writes{0}, reads{0};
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
                frequency = lo;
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
    CHECK(hardware + vfo->getOffset() == 270e6);
    checkLO(4730000000ULL);
    vfo->setOffset(vfo->getOffset() + 12500);
    tick();
    CHECK(hardware + vfo->getOffset() == 270e6);
    checkLO(4730012500ULL);
    tuner::centerTuning("Radio", 100e6);
    tick();
    CHECK(hardware == 100e6 && writes == 2);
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
    morfeus::shutdown();
    CHECK(gui::waterfall.getCenterFrequency() == 270e6);
    sources.tune(110e6);
    CHECK(hardware == 110e6);
    sigpath::vfoManager.deleteVFO(vfo);
    sources.unregisterSource("RX888");
    sources.unregisterSource("RTL-SDR");
    ImGui::DestroyContext();
    std::cout << "Radio integration test passed\n";
}
