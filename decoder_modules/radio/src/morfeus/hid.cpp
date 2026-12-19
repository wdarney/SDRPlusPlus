#include "controller.h"
#include <hidapi.h>
#ifdef __APPLE__
#include <hidapi_darwin.h>
#endif
#include <stdexcept>

namespace morfeus {
    class HidTransport final : public Transport {
        hid_device* device = nullptr;
        bool initialized = false;

    public:
        ~HidTransport() override {
            close();
            if (initialized) { hid_exit(); }
        }

        std::vector<std::string> enumerate() override {
            if (!initialized && hid_init() != 0) { throw std::runtime_error("HID initialization failed."); }
            initialized = true;
            std::vector<std::string> paths;
            auto* list = hid_enumerate(0x10c4, 0xeac9);
            for (auto* item = list; item; item = item->next) {
                if (item->path && *item->path) { paths.emplace_back(item->path); }
            }
            hid_free_enumeration(list);
            return paths;
        }

        void open(const std::string& path) override {
#ifdef __APPLE__
            int exclusive = hid_darwin_get_open_exclusive();
            hid_darwin_set_open_exclusive(0);
#endif
            device = hid_open_path(path.c_str());
#ifdef __APPLE__
            hid_darwin_set_open_exclusive(exclusive);
#endif
            if (!device) { throw std::runtime_error("Cannot open moRFeus. Check USB access."); }
        }

        void close() override {
            if (device) { hid_close(device); }
            device = nullptr;
        }

        Reply exchange(const Request& packet) override {
            Reply reply{};
            if (hid_write(device, packet.data(), packet.size()) != (int)packet.size()) {
                throw std::runtime_error("USB send failed. Check moRFeus.");
            }
            if (hid_read_timeout(device, reply.data(), reply.size(), 1200) != (int)reply.size()) {
                throw std::runtime_error("Missing or incomplete USB response.");
            }
            return reply;
        }
    };

    std::unique_ptr<Transport> makeHidTransport() {
        return std::make_unique<HidTransport>();
    }
}
