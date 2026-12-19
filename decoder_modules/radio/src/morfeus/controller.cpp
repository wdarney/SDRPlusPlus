#include "controller.h"
#include "tuning.h"
#include <algorithm>
#include <stdexcept>

namespace morfeus {
    using namespace std::chrono_literals;

    static uint64_t readRegister(Transport& usb, unsigned char reg) {
        auto data = usb.exchange({0, 0x72, reg});
        if (data[0] != 0x72 || data[1] != reg) {
            throw std::runtime_error("Unexpected moRFeus reply.");
        }
        uint64_t value = 0;
        for (int i = 2; i < 10; ++i) { value = (value << 8) | data[i]; }
        return value;
    }

    static void readStatus(Transport& usb, Status& result) {
        // Register reads also select the corresponding page on the LCD.
        // Take one settings snapshot on scan and finish on the LO display.
        result.current = readRegister(usb, 0x83);
        result.bias = readRegister(usb, 0x84);
        result.mode = readRegister(usb, 0x82);
        result.frequency = readRegister(usb, 0x81);
    }

    static uint64_t writeFrequency(Transport& usb, uint64_t hz) {
        if (hz < minLO || hz > maxLO) { throw std::runtime_error("LO outside mixer range."); }
        Request packet{0, 0x77, 0x81};
        for (int i = 0; i < 8; ++i) { packet[10 - i] = (unsigned char)(hz >> (8 * i)); }
        usb.exchange(packet); // Consume the ACK. Its contents are undocumented.
        std::this_thread::sleep_for(100ms);
        auto actual = readRegister(usb, 0x81);
        if (!matchesLO(hz, actual)) {
            throw std::runtime_error("LO readback mismatch. Requested " + std::to_string(hz) +
                                     " Hz, received " + std::to_string(actual) + " Hz.");
        }
        return actual;
    }

    Controller::Controller(std::unique_ptr<Transport> transport)
        : usb(std::move(transport)), worker(&Controller::run, this) {}

    Controller::~Controller() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            quit = true;
            cancelLocked();
        }
        worker.join();
    }

    Status Controller::status() {
        std::lock_guard<std::mutex> lock(mutex);
        return state;
    }

    void Controller::cancelLocked() {
        ++generation;
        state.armed = false;
        target = 0;
        verifyOnEntry = false;
        wake.notify_one();
    }

    void Controller::request(Action next, std::string path) {
        std::lock_guard<std::mutex> lock(mutex);
        cancelLocked();
        state = {};
        state.busy = true;
        action = next;
        requestedPath = std::move(path);
    }

    void Controller::connect(std::string path) { request(Action::Open, std::move(path)); }
    void Controller::disconnect() { request(Action::Close, {}); }

    bool Controller::arm() {
        std::lock_guard<std::mutex> lock(mutex);
        if (!state.connected || state.mode != 0 || state.armed) { return false; }
        state.message.clear();
        state.armed = true;
        return true;
    }

    void Controller::disarm() {
        std::lock_guard<std::mutex> lock(mutex);
        cancelLocked();
    }

    void Controller::follow(uint64_t lo) {
        std::lock_guard<std::mutex> lock(mutex);
        if (!state.armed || lo == target) { return; }
        // One pending value. Bound the update rate even for continuous drags.
        if (!target && lo) { verifyOnEntry = true; }
        if (!target || matchesLO(target, state.frequency)) { due = Clock::now() + 80ms; }
        target = lo;
        wake.notify_one();
    }

    void Controller::run() {
        std::unique_lock<std::mutex> lock(mutex);
        auto poll = Clock::time_point::max();
        while (!quit) {
            auto now = Clock::now();
            bool pending = state.armed && target && (verifyOnEntry || !matchesLO(target, state.frequency));
            if (action == Action::Idle && !state.connected) {
                wake.wait(lock);
                continue;
            }
            if (action == Action::Idle && now < poll && (!pending || now < due)) {
                wake.wait_until(lock, pending ? std::min(poll, due) : poll);
                continue;
            }

            auto command = action;
            action = Action::Idle;
            auto path = command == Action::Open ? requestedPath : state.path;
            auto revision = generation;
            auto hz = target;
            bool verify = verifyOnEntry;
            lock.unlock();

            try {
                if (command != Action::Idle) {
                    usb->close();
                    Status result;
                    if (command == Action::Open) {
                        result.paths = usb->enumerate();
                        if (path.empty() && result.paths.size() == 1) { path = result.paths.front(); }
                        if (path.empty()) {
                            result.message = result.paths.empty() ? "No moRFeus found." : "Select a USB path.";
                        }
                        else {
                            if (std::find(result.paths.begin(), result.paths.end(), path) == result.paths.end()) {
                                throw std::runtime_error("USB path changed. Scan again.");
                            }
                            usb->open(path);
                            readStatus(*usb, result);
                            result.path = path;
                            result.connected = true;
                        }
                    }
                    lock.lock();
                    if (action != Action::Idle) { continue; }
                    state = std::move(result);
                    poll = state.connected ? Clock::now() + 1s : Clock::time_point::max();
                }
                else if (now >= poll) {
                    // No HID reports while idle. Monitor only the LO during
                    // conversion, without cycling through the settings pages.
                    uint64_t actual = 0;
                    if (hz) {
                        actual = readRegister(*usb, 0x81);
                    }
                    else {
                        auto paths = usb->enumerate();
                        if (std::find(paths.begin(), paths.end(), path) == paths.end()) {
                            throw std::runtime_error("moRFeus disconnected. Scan USB to reconnect.");
                        }
                    }
                    lock.lock();
                    if (action != Action::Idle) { continue; }
                    if (hz && generation == revision && !verifyOnEntry) {
                        // A new request may still be waiting for its write.
                        // Both the previous readback and the requested LO
                        // (within one step) are valid during that interval.
                        if (target && actual != state.frequency && !matchesLO(target, actual)) {
                            cancelLocked();
                            state.message = "LO changed on the device. Tracking stopped.";
                        }
                        state.frequency = actual;
                    }
                    poll = Clock::now() + 1s;
                }
                else {
                    // Re-check mixer mode on the same handle immediately before
                    // each write. Stop, a new target or a new session cancels it.
                    if (readRegister(*usb, 0x82) != 0) {
                        throw std::runtime_error("Set moRFeus to mixer mode and scan again.");
                    }
                    // The front panel may have changed since the last scan.
                    auto initial = verify ? readRegister(*usb, 0x81) : 0;
                    lock.lock();
                    if (quit || revision != generation || hz != target) { continue; }
                    if (verify) {
                        verifyOnEntry = false;
                        state.frequency = initial;
                        if (matchesLO(hz, initial)) { continue; }
                    }
                    lock.unlock();
                    auto actual = writeFrequency(*usb, hz);
                    lock.lock();
                    if (action == Action::Idle) { state.frequency = actual; }
                }
            }
            catch (const std::exception& e) {
                if (lock.owns_lock()) { lock.unlock(); }
                usb->close();
                lock.lock();
                if (action != Action::Idle) { continue; }
                cancelLocked();
                state = {};
                state.message = e.what();
                poll = Clock::time_point::max();
            }
        }
        lock.unlock();
        usb->close();
        // The Darwin HID manager owns a CFRunLoop on this thread. hid_exit
        // must run here, before the worker exits and that run loop disappears.
        usb.reset();
    }
}
