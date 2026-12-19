#pragma once

#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace morfeus {
    using Request = std::array<unsigned char, 17>;
    using Reply = std::array<unsigned char, 16>;

    // Used only on the USB worker. Operations throw on short I/O or timeout.
    struct Transport {
        virtual ~Transport() = default;
        virtual std::vector<std::string> enumerate() = 0;
        virtual void open(const std::string& path) = 0;
        virtual void close() = 0;
        virtual Reply exchange(const Request& packet) = 0;
    };
    std::unique_ptr<Transport> makeHidTransport();

    struct Status {
        std::vector<std::string> paths;
        std::string path;
        std::string message;
        bool connected = false;
        bool busy = false;
        bool armed = false;
        uint64_t frequency = 0;
        uint64_t mode = 0;
        uint64_t current = 0;
        uint64_t bias = 0;
    };

    class Controller {
    public:
        explicit Controller(std::unique_ptr<Transport> transport);
        ~Controller();

        Status status();
        // An empty path scans. A single match opens read-only automatically.
        void connect(std::string path = {});
        void disconnect();
        bool arm();
        void disarm();
        void follow(uint64_t lo);

    private:
        using Clock = std::chrono::steady_clock;
        enum class Action { Idle, Open, Close };
        void request(Action action, std::string path);
        void cancelLocked();
        void run();

        std::unique_ptr<Transport> usb;
        std::mutex mutex;
        std::condition_variable wake;
        Status state;
        Action action = Action::Idle;
        std::string requestedPath;
        uint64_t target = 0;
        uint64_t generation = 0;
        Clock::time_point due;
        bool verifyOnEntry = false;
        bool quit = false;
        std::thread worker;
    };
}
