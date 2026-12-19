#include "morfeus/controller.h"
#include "morfeus/tuning.h"
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

using namespace morfeus;
using namespace std::chrono_literals;

#define CHECK(expr) do { if (!(expr)) { std::cerr << __LINE__ << " failed: " #expr << '\n'; std::abort(); } } while (false)

static void tuning() {
    Settings tuner{24e6, 1766e6, 270e6};
    auto p = plan(tuner, 5000e6, 0);
    CHECK(!p.error && p.receiver == 270e6 && p.lo == 4730000000ULL && !p.inverted);
    p = plan(tuner, 4999e6, 1e6);
    CHECK(!p.error && p.receiver == 269e6 && p.lo == 4730000000ULL);
    p = plan(tuner, 5001e6, -999999);
    CHECK(p.receiver == 270999999 && p.lo == 4730000001ULL);
    CHECK(plan(tuner, 1766e6, 0).lo == 0);
    CHECK(plan(tuner, 1766e6, 1).lo == 1496000001);
    CHECK(plan(tuner, 100e6, 3000).receiver == 100e6);
    CHECK(plan(tuner, 5670e6, 0).lo == maxLO);
    CHECK(plan(tuner, 5670e6, 1).error);
    CHECK(plan(tuner, NAN, 0).error);
    CHECK(plan(tuner, 1e6, 0).error);
    CHECK(plan({0, 1766e6, 600e6}, 6000e6, 0).lo == maxLO);
    CHECK(plan({0, 1766e6, 600e6}, 6000e6, 1).error);
    CHECK(plan({24e6, 1766e6, 270e6, true}, 40e6, 0).lo == 230e6);
    CHECK(plan({0, 30e6, 32e6}, 5000e6, 0).error);
    CHECK(plan({0, 32e6, 28e6}, 5000e6, 0).error);
    CHECK(plan({0, 32e6, NAN}, 5000e6, 0).error);

    Settings hf{10000, 64e6, 32e6};
    CHECK(plan(hf, 5000e6, 0).lo == 4968000000ULL);
    CHECK(plan(hf, 117e6, 0).lo == minLO);
    p = plan(hf, 99e6, 1e6);
    CHECK(!p.error && p.inverted && p.receiver == 33e6 && p.lo == 132e6);
    CHECK(p.lo - p.receiver == 99e6);
    p = plan({64e6, 1750e6, 270e6}, 49e6, 1e6);
    CHECK(!p.error && !p.inverted && p.lo == 220e6 && p.receiver == 269e6);
}

struct Fake : Transport {
    std::vector<std::string> paths{"A", "B"};
    std::atomic<int> writes{0};
    std::atomic<bool> connected{false}, fail{false}, badEcho{false}, mismatch{false};
    std::atomic<uint64_t> mode{0}, hz{4730000000ULL};
    Request last{};
    bool needsReadback = false;

    std::vector<std::string> enumerate() override { return paths; }
    void open(const std::string& path) override { CHECK(path == "B"); connected = true; }
    void close() override { connected = false; }
    Reply exchange(const Request& packet) override {
        CHECK(connected && packet[0] == 0);
        if (fail) { throw std::runtime_error("unplugged"); }
        for (int i = 11; i < 17; ++i) { CHECK(packet[i] == 0); }
        auto reg = packet[2];
        if (needsReadback) { CHECK(packet[1] == 0x72 && reg == 0x81); }
        if (packet[1] == 0x77) {
            CHECK(reg == 0x81 && mode == 0);
            uint64_t value = 0;
            for (int i = 3; i <= 10; ++i) { value = (value << 8) | packet[i]; }
            if (!mismatch) { hz = value; }
            last = packet;
            ++writes;
            needsReadback = true;
            return {0xff}; // No reliance on the write ACK format.
        }
        CHECK(packet[1] == 0x72 && reg >= 0x81 && reg <= 0x84);
        for (int i = 3; i <= 10; ++i) { CHECK(packet[i] == 0); }
        needsReadback = false;
        uint64_t value = reg == 0x81 ? hz.load() : reg == 0x82 ? mode.load() : reg == 0x83 ? 6 : 0;
        Reply reply{0x72, reg};
        if (badEcho) { ++reply[1]; }
        for (int i = 0; i < 8; ++i) { reply[9-i] = (unsigned char)(value >> (8*i)); }
        return reply;
    }
};

template<class Predicate>
void waitFor(Predicate ready) {
    auto end = std::chrono::steady_clock::now() + 3s;
    while (!ready()) {
        CHECK(std::chrono::steady_clock::now() < end);
        std::this_thread::sleep_for(5ms);
    }
}

static void controller() {
    auto transport = std::make_unique<Fake>();
    auto* usb = transport.get();
    Controller c(std::move(transport));
    c.connect();
    waitFor([&] { return !c.status().busy; });
    CHECK(!usb->connected && !c.arm() && c.status().paths.size() == 2);
    c.connect("B");
    waitFor([&] { return c.status().connected; });
    auto s = c.status();
    CHECK(!s.armed && s.frequency == 4730000000ULL && s.mode == 0 && s.current == 6 && s.bias == 0);
    c.follow(4700000000ULL);
    std::this_thread::sleep_for(120ms);
    CHECK(usb->writes == 0 && c.arm());
    for (uint64_t i = 0; i <= 100; ++i) { c.follow(4729999901ULL + i); }
    waitFor([&] { return c.status().frequency == 4730000001ULL; });
    Request expected{0, 0x77, 0x81, 0, 0, 0, 1, 0x19, 0xee, 0x12, 0x81};
    CHECK(usb->writes == 1 && usb->last == expected);
    c.follow(4730000001ULL);
    c.follow(4600000000ULL);
    c.follow(0);
    std::this_thread::sleep_for(120ms);
    CHECK(usb->writes == 1);
    c.follow(4700000000ULL);
    c.disarm();
    std::this_thread::sleep_for(120ms);
    CHECK(usb->writes == 1);

    usb->mismatch = true;
    CHECK(c.arm());
    c.follow(4600000000ULL);
    waitFor([&] { return !c.status().armed; });
    CHECK(usb->writes == 2 && c.status().message.find("mismatch") != std::string::npos);
    usb->mismatch = false;
    usb->paths = {"B"};
    usb->mode = 1;
    c.connect();
    waitFor([&] { return c.status().connected; });
    CHECK(!c.arm() && !c.status().armed && usb->writes == 2);
    usb->mode = 0;
    c.connect();
    waitFor([&] { return c.status().connected; });
    CHECK(!c.status().armed && c.arm());
    usb->fail = true;
    waitFor([&] { return !c.status().connected; }); // Idle disconnect, no tune event.
    CHECK(!c.status().armed && usb->writes == 2);
    usb->fail = false;
    usb->badEcho = true;
    c.connect();
    waitFor([&] { return !c.status().busy; });
    CHECK(!c.status().connected && !c.arm());
    usb->badEcho = false;
    c.connect();
    waitFor([&] { return c.status().connected; });
    CHECK(!c.status().armed && c.arm());
    usb->mode = 1;
    c.follow(1500000000);
    waitFor([&] { return !c.status().armed; });
    CHECK(usb->writes == 2);
    c.disconnect();
    waitFor([&] { return !c.status().busy; });
    CHECK(!usb->connected);
}

int main() {
    tuning();
    controller();
    std::cout << "moRFeus tuning and mock USB tests passed\n";
}
