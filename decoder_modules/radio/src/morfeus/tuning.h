#pragma once

#include <cmath>
#include <cstdint>

namespace morfeus {
    // Outernet v1.6 data sheet. The RF ports have a wider range than the LO.
    constexpr uint64_t minLO = 85000000;
    constexpr uint64_t maxLO = 5400000000;
    constexpr double minRF = 30e6;
    constexpr double maxRF = 6e9;

    struct Settings {
        double minHz;
        double maxHz;
        double ifHz;
        bool alwaysMix = false;

        bool contains(double hz) const { return hz >= minHz && hz <= maxHz; }
        bool valid() const {
            return minHz >= 0 && minHz < maxHz && std::isfinite(maxHz) &&
                   contains(ifHz) && ifHz >= minRF && ifHz <= maxRF;
        }
    };

    struct Plan {
        double rf = 0;
        double receiver = 0;
        uint64_t lo = 0; // Zero means direct reception. Never send zero to USB.
        bool inverted = false;
        const char* error = nullptr;
    };

    // Use the Radio carrier (generalOffset), including for SSB. The receiver
    // center must move opposite the digital VFO so the *carrier* stays at IF.
    inline Plan plan(const Settings& settings, double center, double offset) {
        Plan p;
        p.rf = std::round(center + offset);
        if (!settings.valid()) {
            p.error = "Choose an IF inside the receiver range and 30-6000 MHz.";
        }
        else if (!settings.alwaysMix && settings.contains(p.rf)) {
            p.receiver = std::round(center);
        }
        else if (!(p.rf >= minRF && p.rf <= maxRF)) {
            p.error = "Mixer input must be 30-6000 MHz.";
        }
        else {
            // Prefer the difference LO. For RF below the IF use the sum
            // product. Only the high-side difference product reverses IQ.
            double lo = std::abs(p.rf - settings.ifHz);
            if (lo < minLO) {
                lo = p.rf + settings.ifHz;
                p.inverted = true;
            }
            if (lo < minLO || lo > maxLO) {
                p.error = "No LO in 85-5400 MHz. Try a different IF.";
            }
            else {
                p.lo = (uint64_t)std::llround(lo);
                p.receiver = std::round(settings.ifHz + (p.inverted ? offset : -offset));
            }
        }
        return p;
    }
}
