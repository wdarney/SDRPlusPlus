#pragma once

#include <cmath>
#include <cstdint>

namespace morfeus {
    // Outernet v1.6 data sheet. The RF ports have a wider range than the LO.
    constexpr uint64_t minLO = 85000000;
    constexpr uint64_t maxLO = 5400000000;
    constexpr double minRF = 30e6;
    constexpr double maxRF = 6e9;

    // The fractional-N synthesizer steps by 1.5 to 3 Hz (v1.6 user guide).
    // Keep the actual LO distinct from the request, even within one step.
    inline bool matchesLO(uint64_t requested, uint64_t actual) {
        return requested >= minLO && requested <= maxLO &&
               actual >= minLO && actual <= maxLO &&
               actual >= requested - 3 && actual <= requested + 3;
    }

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
        double rf = 0;      // Radio carrier
        double center = 0;  // RF at the center of the captured spectrum
        double receiver = 0;
        uint64_t lo = 0; // Zero means direct reception. Never send zero to USB.
        bool inverted = false;
        bool sum = false;
        const char* error = nullptr;

        // For low-side conversion RF = LO + IF. For the sum product
        // IF = RF + LO, and for high-side conversion IF = LO - RF.
        double receiverFor(uint64_t actual) const {
            if (!matchesLO(lo, actual)) { return receiver; }
            double delta = (double)actual - (double)lo;
            return receiver + (inverted || sum ? delta : -delta);
        }
    };

    // Use the carrier to decide when to mix. Translate the entire passband
    // together so an in-band VFO move leaves both hardware tuners alone.
    inline Plan plan(const Settings& settings, double center, double offset) {
        Plan p;
        p.rf = std::round(center + offset);
        p.center = std::round(center);
        if (!settings.valid()) {
            p.error = "Choose an IF inside the receiver range and 30-6000 MHz.";
        }
        else if (!settings.alwaysMix && settings.contains(p.rf)) {
            p.receiver = p.center;
        }
        else if (!(p.rf >= minRF && p.rf <= maxRF && p.center >= minRF && p.center <= maxRF)) {
            p.error = "Mixer input must be 30-6000 MHz.";
        }
        else {
            // Prefer the difference LO. For RF below the IF use the sum
            // product. Only the high-side difference product reverses IQ.
            double lo = std::abs(p.center - settings.ifHz);
            if (lo < minLO) {
                lo = p.center + settings.ifHz;
                p.inverted = true;
            }
            if (lo < minLO || lo > maxLO) {
                p.error = "No LO in 85-5400 MHz. Try a different IF.";
            }
            else {
                p.lo = (uint64_t)std::llround(lo);
                p.sum = !p.inverted && p.center < settings.ifHz;
                p.receiver = settings.ifHz;
            }
        }
        return p;
    }
}
