module;
#include <cstdint>
#include <cstring>

export module usb.control;

export {
// Endpoint 0 of a USB device: the control transfers, whatever the device does
// with them. All of it runs where the Port's events come from (an interrupt or
// a loop that polls), and nothing waits.
//
// Port is the processor's (device.usb), or a test's. Handler is the device:
//   bool request(const USBRequest&)     a request has come in. It answers with one of reply(),
//                                       done() and receive(), or returns false for what it has not
//   bool received(const USBRequest&)    the data of a receive() is there. False: it is wrong
//   void finished()                     a transfer has ended, its last packet is out or in.
//                                       Not for one that failed or that the host gave up

struct USBRequest {
    uint8_t type, request;
    uint16_t value, index, length;
};
static_assert(sizeof(USBRequest) == 8);

template <typename Port, typename Handler>
class USBControl {
 public:
    constexpr explicit USBControl(Handler& handler) :
        handler_(handler) {}

    // ---- from the handler's request()

    // The data of a read: as much of it as the host asked for. What is shorter
    // than that ends with a short packet, if need be an empty one. The data stays
    // in use until finished().
    bool reply(const void* data, uint32_t length) {
        short_ = length < request_.length;
        left_ = short_ ? length : request_.length;
        next_ = static_cast<const uint8_t*>(data);
        stage_ = Stage::DATA_IN;
        send_packet();
        return true;
    }
    // A request without data is done
    bool done() {
        stage_ = Stage::STATUS_IN;
        Port::tx_start(0, nullptr, 0);
        return true;
    }
    // The data of a write goes to data, which has room for size bytes
    bool receive(void* data, uint32_t size) {
        if (request_.length > size) return false;
        store_ = static_cast<uint8_t*>(data);
        left_ = request_.length;
        stage_ = Stage::DATA_OUT;
        return true;
    }

    // ---- from the Port's events

    void reset() { stage_ = Stage::IDLE; }

    void packet_received(bool setup) {
        uint8_t packet[Port::packet_size];
        refused_ = false;
        const uint32_t count = Port::rx_length(0), length = count < sizeof(packet) ? count : sizeof(packet);
        Port::rx_read(0, packet, length);
        if (setup) {
            stage_ = Stage::IDLE;                   // it ends whatever was before it
            if (length == sizeof(request_)) {
                std::memcpy(&request_, packet, sizeof(request_));
                const bool write_with_data = !(request_.type & 0x80) && request_.length != 0;
                if (!handler_.request(request_) || write_with_data != (stage_ == Stage::DATA_OUT)) refuse();
            }
        } else if (stage_ == Stage::DATA_OUT) {
            const bool too_long = count > left_;                // more than it said
            const uint32_t part = too_long ? 0 : length;
            std::memcpy(store_, packet, part);
            store_ += part;
            left_ -= part;
            if (too_long) refuse();
            else if (left_ == 0) handler_.received(request_) ? static_cast<void>(done()) : refuse();
            else if (length < Port::packet_size) refuse();      // less than it said
        } else if (stage_ == Stage::STATUS_OUT) {
            // the empty packet with which the host ends a read
            stage_ = Stage::IDLE;
            Port::rx_accept(0);
            handler_.finished();
            return;
        }
        if (refused_) return;       // the next setup packet comes through and ends it
        Port::rx_accept(0);
    }

    void packet_sent() {
        if (stage_ == Stage::DATA_IN) {
            if (left_ != 0 || short_) send_packet();
            else stage_ = Stage::STATUS_OUT;
        } else if (stage_ == Stage::STATUS_IN) {
            stage_ = Stage::IDLE;
            handler_.finished();
        }
    }

 private:
    enum class Stage : uint8_t { IDLE,
                                 DATA_IN,
                                 STATUS_OUT,
                                 DATA_OUT,
                                 STATUS_IN };

    void refuse() {
        stage_ = Stage::IDLE;
        refused_ = true;
        // both ways: what the host sends with such a request is not taken either
        Port::tx_stall(0);
        Port::rx_stall(0);
    }
    void send_packet() {
        const uint32_t length = left_ < Port::packet_size ? left_ : Port::packet_size;
        Port::tx_start(0, next_, length);
        next_ += length;
        left_ -= length;
        if (length < Port::packet_size) short_ = false;
    }

    Handler& handler_;
    USBRequest request_{};
    Stage stage_ = Stage::IDLE;
    bool short_ = false, refused_ = false;
    uint32_t left_ = 0;
    const uint8_t* next_ = nullptr;
    uint8_t* store_ = nullptr;
};

// --------------------------------------------------------------- descriptors

constexpr uint8_t usb_low(uint16_t value) { return value & 0xFF; }
constexpr uint8_t usb_high(uint16_t value) { return value >> 8; }

// Text as a string descriptor: its length. buffer has room for size bytes, and
// 254 are the most that one can have: 126 characters.
constexpr uint32_t usb_string_descriptor(const char* text, uint8_t* buffer, uint32_t size) {
    uint32_t length = 2;
    while (*text != 0 && length + 2 <= size) {
        buffer[length++] = *text++;
        buffer[length++] = 0;
    }
    buffer[0] = length;
    buffer[1] = 3;
    return length;
}
inline constexpr uint8_t usb_language_descriptor[] = {4, 3, 0x09, 0x04};     // english
}
