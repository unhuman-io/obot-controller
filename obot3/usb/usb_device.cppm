module;
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>

export module usb.device;

export {
// An obot node as a USB device: what a host sees of it and how it answers.
// The packets go through a Port, which is the processor's (device.usb), so a
// PC can test this with a port that plays the host (test/test_usb.cpp).
//
// To a host it is the device that the obot_g474 firmware is: the same ids,
// interfaces and endpoints, for the usb_rt kernel driver, motor_util and
// dfu-util.
//   endpoint 1    the text api: a request, and its reply as one transfer
//   endpoint 2    MotorCommand in, the newest MotorStatus out
//   interface 1   DFU run time: a detach request ends in the bootloader
//
// Everything of endpoint 0 is done from the interrupt and nothing in it waits:
// a reply that is longer than a packet, the new address and a detach follow
// from the interrupts of the packets before them.

inline constexpr int usb_text_endpoint = 1, usb_motor_endpoint = 2;

// --------------------------------------------------------------- descriptors

enum USBString : uint8_t {
    USB_STRING_LANGUAGE,
    USB_STRING_MANUFACTURER,
    USB_STRING_PRODUCT,
    USB_STRING_SERIAL,
    USB_STRING_VERSION,
    USB_STRING_NAME,
    USB_STRING_DFU,
    USB_STRING_COUNT,
};

inline constexpr uint8_t usb_low(uint16_t value) { return value & 0xFF; }
inline constexpr uint8_t usb_high(uint16_t value) { return value >> 8; }

template <std::size_t... n>
constexpr auto usb_join(const std::array<uint8_t, n>&... parts) {
    std::array<uint8_t, (n + ...)> all{};
    std::size_t at = 0;
    const auto add = [&](const auto& part) {
        for (const uint8_t byte : part) all[at++] = byte;
    };
    (add(parts), ...);
    return all;
}

constexpr std::array<uint8_t, 9> usb_interface(uint8_t number, uint8_t endpoints, uint8_t interface_class, uint8_t subclass, uint8_t protocol, uint8_t string) {
    return {9, 4, number, 0, endpoints, interface_class, subclass, protocol, string};
}
constexpr std::array<uint8_t, 7> usb_bulk_endpoint(uint8_t address, uint8_t interval) {
    return {7, 5, address, 2, 64, 0, interval};
}

inline constexpr uint8_t usb_dfu_interface = 1;

inline constexpr std::array<uint8_t, 18> usb_device_descriptor = {
    18, 1,
    0x00, 0x02,                                 // USB 2.0
    0xFF, 0, 0,                                 // the vendor's class
    64,                                         // endpoint 0 packets
    0x93, 0x32,                                 // Unhuman's vendor id
    0x00, 0x01,                                 // a motor controller
    0x00, 0x02,
    USB_STRING_MANUFACTURER, USB_STRING_PRODUCT, USB_STRING_SERIAL,
    1                                           // configuration
};

inline constexpr auto usb_configuration_descriptor = [] {
    auto all = usb_join(
        std::array<uint8_t, 9>{9, 2, 0, 0, 2, 1, USB_STRING_VERSION, 0xC0, 50},     // 2 interfaces, self powered, 100 mA
        usb_interface(0, 4, 0, 0, 0, USB_STRING_NAME),
        usb_bulk_endpoint(0x80 | usb_motor_endpoint, 0), usb_bulk_endpoint(usb_motor_endpoint, 0),
        usb_bulk_endpoint(0x80 | usb_text_endpoint, 0x10), usb_bulk_endpoint(usb_text_endpoint, 0x10),
        usb_interface(usb_dfu_interface, 0, 0xFE, 1, 1, USB_STRING_DFU),
        // can download and upload, and detaches by itself, 255 ms, 2 KB, DFU 1.1a
        std::array<uint8_t, 9>{9, 0x21, 0x0B, 0xFF, 0, 0x00, 0x08, 0x1A, 0x01});
    all[2] = usb_low(all.size());
    all[3] = usb_high(all.size());
    return all;
}();

// ------------------------------------------------------------------- device

struct USBRequest {
    uint8_t type, request;
    uint16_t value, index, length;
};
static_assert(sizeof(USBRequest) == 8);

// What the application is, and what is told to it. The callbacks come from the
// USB interrupt.
struct USBApplication {
    const char* (*string)(USBString which);                         // MANUFACTURER to DFU
    void (*text)(const uint8_t* data, uint32_t length);             // a packet of a text request
    void (*command)(const uint8_t* data, uint32_t length);          // a packet for the motor
    void (*detach)();                                               // the host wants the bootloader; its request has been answered
};

template <typename Port, const USBApplication& application>
class USBDevice {
 public:
    // The host has configured the device: it is in use
    bool configured() const { return configuration_ != 0; }

    // ---- from the application

    // The status the host gets with its next read, from one context, see Port::tx_newest
    bool send_status(const void* data, uint32_t length) {
        return configured() && Port::tx_newest(usb_motor_endpoint, static_cast<const uint8_t*>(data), length);
    }

    // A text reply, from the background. One transfer: the host reads packets
    // until a short one, which is empty if the reply fills its last packet.
    // The data stays in use until text_busy() is false.
    // With the USB interrupt off: a reset of the bus in here would leave the endpoint
    // on that it has just taken away. Nothing is sent to an endpoint that the host has halted.
    void send_text(const void* data, uint32_t length) {
        if (!configured() || !Port::tx_open(usb_text_endpoint)) return;
        text_next_ = static_cast<const uint8_t*>(data);
        text_left_ = length;
        text_end_ = false;
        text_active_ = true;
        send_text_packet();
    }
    bool text_busy() const { return text_active_; }
    // Gives up the reply that is being sent, which a host that has asked
    // something else doesn't want. False: call again, at the earliest after
    // Port::packet_time_us.
    bool cancel_text() {
        text_active_ = false;       // a packet that is on the bus is the last
        return Port::tx_cancel(usb_text_endpoint);
    }

    // ---- from Port::interrupt

    void reset() {
        configure(0);
        control_ = Control::IDLE;
        after_status_ = AfterStatus::NOTHING;
        Port::open(0, Port::control);
        Port::set_address(0);
    }

    void received(int endpoint, bool setup) {
        const uint32_t length = Port::rx_length(endpoint) < sizeof(packet_) ? Port::rx_length(endpoint) : sizeof(packet_);
        if (endpoint == 0) {
            if (setup && length == sizeof(USBRequest)) {
                Port::rx_read(0, packet_, length);
                USBRequest request;
                std::memcpy(&request, packet_, sizeof(request));
                control_ = Control::IDLE;           // a setup packet ends whatever was before it
                after_status_ = AfterStatus::NOTHING;
                if (!serve(request)) {
                    // both ways: what the host sends with such a request is not taken either.
                    // The next setup packet comes through and ends it
                    Port::tx_stall(0);
                    Port::rx_stall(0);
                    return;
                }
            }
            // else the empty packet with which the host ends a read
            Port::rx_accept(0);
            return;
        }
        Port::rx_read(endpoint, packet_, length);
        Port::rx_accept(endpoint);
        if (endpoint == usb_text_endpoint) application.text(packet_, length);
        if (endpoint == usb_motor_endpoint) application.command(packet_, length);
    }

    void sent(int endpoint) {
        if (endpoint == 0) {
            control_sent();
        } else if (endpoint == usb_text_endpoint && text_active_) {
            if (text_end_) text_active_ = false;
            else send_text_packet();
        }
    }

 private:
    enum class Control : uint8_t { IDLE,
                                   DATA,
                                   STATUS };
    enum class AfterStatus : uint8_t { NOTHING,
                                       ADDRESS,
                                       DETACH };

    void send_text_packet() {
        const uint32_t length = text_left_ < Port::packet_size ? text_left_ : Port::packet_size;
        const uint8_t* data = text_next_;
        text_next_ += length;
        text_left_ -= length;
        text_end_ = length < Port::packet_size;
        Port::tx_start(usb_text_endpoint, data, length);
    }

    // The reply to a read: as much of it as the host asked for. One that is
    // shorter than that ends with a short packet, if need be an empty one.
    bool reply(const uint8_t* data, uint32_t length, const USBRequest& request) {
        control_short_ = length < request.length;
        control_left_ = control_short_ ? length : request.length;
        control_next_ = data;
        control_ = Control::DATA;
        send_control_packet();
        return true;
    }
    void send_control_packet() {
        const uint32_t length = control_left_ < Port::packet_size ? control_left_ : Port::packet_size;
        Port::tx_start(0, control_next_, length);
        control_next_ += length;
        control_left_ -= length;
        if (length < Port::packet_size) control_short_ = false;
        if (control_left_ == 0 && !control_short_) control_ = Control::IDLE;
    }
    // The empty packet that says a request without data is done
    bool done(AfterStatus after = AfterStatus::NOTHING) {
        control_ = Control::STATUS;
        after_status_ = after;
        Port::tx_start(0, nullptr, 0);
        return true;
    }
    void control_sent() {
        if (control_ == Control::DATA) {
            send_control_packet();
        } else if (control_ == Control::STATUS) {
            control_ = Control::IDLE;
            const AfterStatus after = after_status_;
            after_status_ = AfterStatus::NOTHING;
            if (after == AfterStatus::ADDRESS) Port::set_address(address_);     // not before: the packet was still from the old one
            if (after == AfterStatus::DETACH) application.detach();
        }
    }

    bool reply_byte(uint8_t byte, const USBRequest& request) {
        buffer_[0] = byte;
        return reply(buffer_, 1, request);
    }
    bool reply_string(uint32_t index, const USBRequest& request) {
        if (index >= USB_STRING_COUNT) return false;
        if (index == USB_STRING_LANGUAGE) {
            static constexpr uint8_t english[] = {4, 3, 0x09, 0x04};
            return reply(english, sizeof(english), request);
        }
        const char* text = application.string(static_cast<USBString>(index));
        uint32_t length = 2;
        while (*text != 0 && length + 2 <= sizeof(buffer_)) {
            buffer_[length++] = *text++;
            buffer_[length++] = 0;
        }
        buffer_[0] = length;
        buffer_[1] = 3;
        return reply(buffer_, length, request);
    }

    // False: the request is not one of this device, which a stall tells the host
    bool serve(const USBRequest& r) {
        constexpr uint8_t in = 0x80, to_interface = 1, to_endpoint = 2, of_class = 0x20;
        enum { GET_STATUS,
               CLEAR_FEATURE,
               SET_FEATURE = 3,
               SET_ADDRESS = 5,
               GET_DESCRIPTOR,
               GET_CONFIGURATION = 8,
               SET_CONFIGURATION,
               GET_INTERFACE,
               SET_INTERFACE };
        enum { DFU_DETACH,
               DFU_GETSTATUS = 3,
               DFU_GETSTATE  = 5 };
        if (!(r.type & in) && r.length != 0) return false;                      // nothing here takes data
        const bool motor_endpoint = configured() && (r.index & 0x7F) >= 1 && (r.index & 0x7F) <= 2;
        const int endpoint = r.index & 0x7F;
        const bool endpoint_in = (r.index & 0x80) != 0;

        switch (r.type) {
            case in:
                switch (r.request) {
                    case GET_STATUS:
                        buffer_[0] = 1;     // self powered
                        buffer_[1] = 0;
                        return reply(buffer_, 2, r);
                    case GET_CONFIGURATION: return reply_byte(configuration_, r);
                    case GET_DESCRIPTOR:
                        switch (r.value >> 8) {
                            case 1: return reply(usb_device_descriptor.data(), usb_device_descriptor.size(), r);
                            case 2: return reply(usb_configuration_descriptor.data(), usb_configuration_descriptor.size(), r);
                            case 3: return reply_string(r.value & 0xFF, r);
                        }
                        return false;       // also the one for high speed, which it has not
                }
                return false;
            case 0:
                switch (r.request) {
                    case SET_ADDRESS:
                        address_ = r.value & 0x7F;
                        return done(AfterStatus::ADDRESS);
                    case SET_CONFIGURATION:
                        if (r.value > 1) return false;
                        configure(r.value);
                        return done();
                }
                return false;
            case in | to_interface:
                if (!configured() || r.index > usb_dfu_interface) return false;
                if (r.request == GET_INTERFACE) return reply_byte(0, r);
                if (r.request == GET_STATUS) {
                    buffer_[0] = buffer_[1] = 0;
                    return reply(buffer_, 2, r);
                }
                return false;
            case to_interface:
                if (!configured() || r.request != SET_INTERFACE || r.index > usb_dfu_interface || r.value != 0) return false;
                if (r.index == 0) configure(1);     // the endpoints start over
                return done();
            case in | to_endpoint:
                if (r.request != GET_STATUS) return false;
                if (endpoint != 0 && !motor_endpoint) return false;
                buffer_[0] = endpoint != 0 && (endpoint_in ? Port::tx_stalled(endpoint) : Port::rx_stalled(endpoint));
                buffer_[1] = 0;
                return reply(buffer_, 2, r);
            case to_endpoint:
                if (r.value != 0 || !motor_endpoint) return endpoint == 0 && r.value == 0 && r.request == CLEAR_FEATURE && done();
                if (r.request == SET_FEATURE) {
                    if (endpoint_in && endpoint == usb_text_endpoint) text_active_ = false;
                    endpoint_in ? Port::tx_stall(endpoint) : Port::rx_stall(endpoint);
                    return done();
                }
                if (r.request == CLEAR_FEATURE) {
                    if (endpoint_in && endpoint == usb_text_endpoint) text_active_ = false;
                    endpoint_in ? Port::tx_restart(endpoint) : Port::rx_restart(endpoint);
                    return done();
                }
                return false;
            case in | of_class | to_interface:
                if (r.index != usb_dfu_interface) return false;
                if (r.request == DFU_GETSTATUS) {
                    std::memset(buffer_, 0, 6);     // no error, nothing to wait for, the application runs
                    return reply(buffer_, 6, r);
                }
                if (r.request == DFU_GETSTATE) return reply_byte(0, r);
                return false;
            case of_class | to_interface:
                if (r.index != usb_dfu_interface || r.request != DFU_DETACH) return false;
                return done(AfterStatus::DETACH);
        }
        return false;
    }

    void configure(uint8_t configuration) {
        text_active_ = false;
        for (const int endpoint : {usb_text_endpoint, usb_motor_endpoint}) {
            if (configuration != 0) Port::open(endpoint, Port::bulk);
            else Port::close(endpoint);
        }
        configuration_ = configuration;
    }

    alignas(4) uint8_t packet_[Port::packet_size] = {};      // received
    uint8_t buffer_[254] = {};                          // replies that are put together here: a string of up to 126 characters
    const uint8_t* control_next_ = nullptr;
    uint32_t control_left_ = 0;
    bool control_short_ = false;
    Control control_ = Control::IDLE;
    AfterStatus after_status_ = AfterStatus::NOTHING;
    uint8_t address_ = 0;
    volatile uint8_t configuration_ = 0;

    const uint8_t* text_next_ = nullptr;
    uint32_t text_left_ = 0;
    bool text_end_ = false;
    volatile bool text_active_ = false;
};
}
