#include "panel.h"
#include "controller.h"
#include "tuning.h"
#include <core.h>
#include <gui/gui.h>
#include <gui/style.h>
#include <signal_path/signal_path.h>
#include <algorithm>

namespace morfeus {
    using Clock = std::chrono::steady_clock;

    struct Profile {
        std::string source;
        std::string mode;
        Settings defaults{};

        // An RX888 HF profile at one ADC clock may not be usable at another.
        std::string key() const {
            return mode == "HF" ? mode + "-" + std::to_string((uint64_t)defaults.maxHz) : mode;
        }
    };

    // Both sources publish the same control.v1 wire layout. Only CONTROL_GET
    // is used. In particular, never change sampling, ADC clock or antenna.
    static Profile receiverProfile(const std::string& source) {
        Profile p{source, "Custom", {0, 0, 0}};
        if (source != "RX888" && source != "RTL-SDR") { return p; }
        const char* iface = source == "RX888" ? "rx888_source.control.v1" : "rtl_sdr_source.control.v1";
        struct {
            char request[4096];
            char response[32768];
            bool ok;
        } msg{};
        if (!core::modComManager.interfaceExists(iface) ||
            !core::modComManager.callInterface(iface, 1, nullptr, &msg) || !msg.ok) { return p; }
        auto info = json::parse(msg.response, nullptr, false);
        if (!info.is_object() || !info.contains("mode") || !info["mode"].is_string()) { return p; }
        std::string mode = info["mode"];
        if (source == "RX888") {
            if (mode == "HF" && info.contains("adcClockMHz") && info["adcClockMHz"].is_number()) {
                double adc = info["adcClockMHz"].get<double>() * 1e6;
                if (!(adc >= 16e6 && adc <= 130e6)) { return p; }
                double limit = adc / 2;
                p.mode = "HF";
                p.defaults = {10000, limit, std::min(32e6, limit - 1e6)};
            }
            else if (mode == "VHF") {
                p.mode = "VHF";
                p.defaults = {64e6, 1750e6, 270e6};
            }
        }
        else if (mode == "Disabled") {
            bool v4 = false;
            for (auto& dev : info["devices"]) {
                if (dev["id"] == info["deviceId"] && dev["label"].is_string()) {
                    v4 = dev["label"].get<std::string>().find("V4") != std::string::npos;
                }
            }
            p.mode = v4 ? "V4" : "Tuner";
            p.defaults = {v4 ? 0.5e6 : 24e6, 1766e6, 270e6};
        }
        else {
            p.mode = "Direct sampling";
            p.defaults = {0.5e6, 24e6, 0};
        }
        return p;
    }

    // One physical receiver and one HID worker, even with several Radio VFOs.
    class Panel {
    public:
        explicit Panel(ConfigManager& config) : config(config) {
            gui::mainWindow.onTuningUpdate.bindHandler(&updateHandler);
            device.connect();
        }

        ~Panel() {
            gui::mainWindow.onTuningUpdate.unbindHandler(&updateHandler);
            if (!owner.empty()) { stop(); }
        }

        void release(const std::string& radio) {
            if (owner == radio) { stop(); }
        }

        void draw(const std::string& radio);

    private:
        bool refreshProfile(bool force = false);
        void saveSettings();
        void update(double center);
        void stop(const std::string& reason = {});

        ConfigManager& config;
        Controller device{makeHidTransport()};
        EventHandler<double> updateHandler{[](double hz, void* ctx) { ((Panel*)ctx)->update(hz); }, this};
        Profile profile;
        Clock::time_point nextCheck{};
        Settings settings{};
        std::string owner;
        std::string notice;
        double lastReceiver = 0;
    };

    bool Panel::refreshProfile(bool force) {
        auto source = sigpath::sourceManager.getSelectedSourceName();
        if (!force && source == profile.source && Clock::now() < nextCheck) { return false; }
        nextCheck = Clock::now() + std::chrono::milliseconds(500);
        auto next = receiverProfile(source);
        if (source == profile.source && next.mode == profile.mode &&
            next.defaults.maxHz == profile.defaults.maxHz) { return false; }
        if (!owner.empty()) { stop("Receiver or mode changed. Check the IF and enable tracking again."); }
        profile = next;
        settings = profile.defaults;
        config.acquire();
        auto key = profile.key();
        if (config.conf.contains("moRFeus") && config.conf["moRFeus"].contains(source) &&
            config.conf["moRFeus"][source].contains(key)) {
            auto& saved = config.conf["moRFeus"][source][key];
            if (saved.contains("minHz") && saved["minHz"].is_number()) { settings.minHz = saved["minHz"]; }
            if (saved.contains("maxHz") && saved["maxHz"].is_number()) { settings.maxHz = saved["maxHz"]; }
            if (saved.contains("ifHz") && saved["ifHz"].is_number()) { settings.ifHz = saved["ifHz"]; }
            if (saved.contains("alwaysMix") && saved["alwaysMix"].is_boolean()) { settings.alwaysMix = saved["alwaysMix"]; }
        }
        config.release();
        return true;
    }

    void Panel::saveSettings() {
        config.acquire();
        config.conf["moRFeus"][profile.source][profile.key()] = {
            {"minHz", settings.minHz}, {"maxHz", settings.maxHz},
            {"ifHz", settings.ifHz}, {"alwaysMix", settings.alwaysMix}
        };
        config.release(true);
    }

    void Panel::stop(const std::string& reason) {
        device.disarm();
        sigpath::sourceManager.releaseTuning(this);
        sigpath::iqFrontEnd.setConverterInversion(false);
        // Restore the physical dial without sending the out-of-band RF to
        // the receiver. Also leave a usable startup frequency on normal quit.
        if (lastReceiver > 0 && gui::waterfall.getCenterFrequency() != lastReceiver) {
            gui::waterfall.setCenterFrequency(lastReceiver);
            sigpath::vfoManager.applyFrequencyLocks(lastReceiver);
            auto it = gui::waterfall.vfos.find(gui::waterfall.selectedVFO);
            double offset = it == gui::waterfall.vfos.end() ? 0 : it->second->generalOffset;
            gui::freqSelect.setFrequency(lastReceiver + offset);
            core::configManager.acquire();
            core::configManager.conf["frequency"] = lastReceiver;
            core::configManager.release(true);
        }
        owner.clear();
        notice = reason;
    }

    void Panel::update(double center) {
        if (owner.empty()) { return; }
        if (refreshProfile()) { return; }
        if (!device.status().armed) { return stop("Tracking stopped. Check moRFeus."); }
        if (!sigpath::vfoManager.vfoExists(owner)) { return stop(); }
        Plan p = plan(settings, center, sigpath::vfoManager.getOffset(owner));
        if (p.error) {
            device.follow(0);
            return;
        }
        // A wide waterfall can leave the hardware center beyond a band
        // edge even though the carrier is legal. Center only in that case.
        if (!settings.contains(p.receiver)) {
            tuner::centerTuning(owner, p.rf);
            p = plan(settings, p.rf, 0);
        }
        if (!sigpath::sourceManager.tuneReceiver(this, p.receiver)) {
            return stop("Receiver control lost. Check the source, offset and Rigctl.");
        }
        lastReceiver = p.receiver;
        sigpath::iqFrontEnd.setConverterInversion(p.inverted);
        device.follow(p.lo);
    }

    static bool inputMHz(const char* label, double& hz) {
        ImGui::LeftLabel(label);
        ImGui::FillWidth();
        double mhz = hz / 1e6;
        if (!ImGui::InputDouble(("##" + std::string(label)).c_str(), &mhz, 0, 0, "%.6f")) { return false; }
        if (!std::isfinite(mhz) || mhz < 0 || mhz > 1e6) { return false; }
        hz = std::round(mhz * 1e6);
        return true;
    }

    void Panel::draw(const std::string& radio) {
        if (!owner.empty() && owner != radio) {
            ImGui::TextWrapped("Tracking %s. Stop tracking there to change VFO.", owner.c_str());
            return;
        }
        refreshProfile();
        bool active = !owner.empty();
        Status state = device.status();
        if (state.busy) { ImGui::TextUnformatted("Reading moRFeus..."); }
        else if (!active) {
            if (ImGui::Button("Scan USB")) {
                notice.clear();
                device.connect();
            }
            if (state.connected) {
                ImGui::SameLine();
                if (ImGui::Button("Disconnect")) { device.disconnect(); }
            }
            if (state.paths.size() > 1) {
                ImGui::FillWidth();
                if (ImGui::BeginCombo("##path", state.path.empty() ? "Select USB path" : state.path.c_str())) {
                    for (auto& path : state.paths) {
                        if (ImGui::Selectable(path.c_str(), path == state.path)) { device.connect(path); }
                    }
                    ImGui::EndCombo();
                }
            }
        }
        if (!state.message.empty()) { ImGui::TextWrapped("%s", state.message.c_str()); }
        if (state.connected) {
            ImGui::Text("LO   %.6f MHz", state.frequency / 1e6);
            ImGui::TextWrapped("%s  |  Current %llu  |  Bias tee %s",
                state.mode == 0 ? "Mixer" : state.mode == 1 ? "Generator" : "Unknown mode",
                (unsigned long long)state.current, state.bias ? "on" : "off");
            if (state.mode != 0) { ImGui::TextWrapped("Select mixer mode on moRFeus."); }
        }
        if (!notice.empty()) { ImGui::TextWrapped("%s", notice.c_str()); }
        if (profile.source.empty()) { ImGui::TextUnformatted("Select an SDR source."); return; }

        ImGui::Separator();
        ImGui::TextWrapped("%s / %s", profile.source.c_str(), profile.mode.c_str());
        if (!active) {
            bool changed = inputMHz("Min MHz", settings.minHz);
            changed |= inputMHz("Max MHz", settings.maxHz);
            changed |= inputMHz("IF MHz", settings.ifHz);
            changed |= ImGui::Checkbox("Always use mixer", &settings.alwaysMix);
            if (ImGui::Button("Reset limits and IF")) {
                settings = profile.defaults;
                changed = true;
            }
            if (changed) { saveSettings(); }
        }
        else {
            ImGui::Text("IF   %.6f MHz", settings.ifHz / 1e6);
            ImGui::Text("SDR center   %.6f MHz", lastReceiver / 1e6);
        }

        auto p = plan(settings, gui::waterfall.getCenterFrequency(), sigpath::vfoManager.getOffset(radio));
        ImGui::Text("RF   %.6f MHz", p.rf / 1e6);
        if (p.error) { ImGui::TextWrapped("%s%s", active ? "Paused. " : "", p.error); }
        else if (!p.lo) { ImGui::TextWrapped("Direct reception. Bypass the mixer in the RF path."); }
        else {
            ImGui::Text("Target LO   %.6f MHz", p.lo / 1e6);
            ImGui::TextUnformatted(p.inverted ? "High side (IQ corrected)" :
                                   p.rf < settings.ifHz ? "Sum output" : "Low side");
        }

        if (active) {
            if (ImGui::Button("Stop tracking", ImVec2(-1, 0))) { stop(); }
        }
        else {
            bool ready = state.connected && state.mode == 0 && !p.error;
            if (!ready) { style::beginDisabled(); }
            if (ImGui::Button("Track this VFO", ImVec2(-1, 0))) {
                if (refreshProfile(true)) {
                    notice = "Receiver changed. Check the settings before tracking.";
                }
                else if (!sigpath::sourceManager.claimTuning(this, profile.source)) {
                    notice = "Set Source offset to None and stop panadapter control.";
                }
                else if (!device.arm()) { sigpath::sourceManager.releaseTuning(this); }
                else {
                    notice.clear();
                    owner = radio;
                    lastReceiver = 0;
                    update(gui::waterfall.getCenterFrequency());
                }
            }
            if (!ready) { style::endDisabled(); }
        }
    }

    static std::unique_ptr<Panel> panel;

    void draw(const std::string& radio, ConfigManager& config) {
        ImGui::PushID(radio.c_str());
        if (ImGui::CollapsingHeader("moRFeus")) {
            if (!panel) { panel = std::make_unique<Panel>(config); }
            panel->draw(radio);
        }
        ImGui::PopID();
    }

    void release(const std::string& radio) {
        if (panel) { panel->release(radio); }
    }

    void shutdown() { panel.reset(); }
}
