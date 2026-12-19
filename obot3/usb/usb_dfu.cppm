module;
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>

export module usb.dfu;
export import usb.control;

export {
// A bootloader as a USB device that dfu-util loads, with the protocol of the
// one in ST's system memory (DfuSe, AN3156): an address can be given, so
//
//   dfu-util -a0 -s 0x08002000:leave -D application.bin
//
// works as it does with that one. The difference is the time. A host sleeps for
// as long as a status tells it to, and ST's says 50 ms and more for every
// write. This one always says 0 and has the host's next request wait for as
// long as the flash really takes: a control transfer may take seconds.
//
// What is done to the flash is done in work(), which the bootloader's loop calls
// between the Port's events. It starts when the transfer with the status
// dfuDNBUSY has ended: the next request can then come in meanwhile, and waits.
//
// Flash is the processor's part, static functions:
//   base(), end()              the flash
//   application_address()      only from here on is erased and written
//   page_size()
//   rom(), rom_end()           the system memory: it can be read, and leaving to
//                              its address starts ST's bootloader
//   at(address)                a pointer to read at an address
//   erase_page(address)        0, or the error flags of the flash
//   program(address, bytes)    writes word_size bytes at a multiple of word_size: 0 or the error flags
//   word_size
//   kick()                     the watchdog

enum class DFUState : uint8_t {
    IDLE          = 2,
    DOWNLOAD_SYNC = 3,
    DOWNLOAD_BUSY = 4,
    DOWNLOAD_IDLE = 5,
    MANIFEST_SYNC = 6,
    MANIFEST      = 7,
    UPLOAD_IDLE   = 9,
    ERROR         = 10,
};
enum class DFUStatus : uint8_t {
    OK          = 0,
    ERR_TARGET  = 1,
    ERR_WRITE   = 3,
    ERR_ERASE   = 4,
    ERR_VERIFY  = 7,
    ERR_ADDRESS = 8,
    ERR_STALLED = 15,
};

inline constexpr uint32_t dfu_transfer_size = 2048;
inline constexpr uint8_t dfu_interface = 0;
// Not the application's, 0x0100: the usb_rt kernel driver takes a device with
// that for a motor and looks at its endpoints without asking whether there are
// any. A DFU interface has none, and that stops the host's USB until it is
// started again (unhuman-io/usb_rt_driver#26). A host that is to load boards
// without being root needs a udev rule for this one.
inline constexpr uint16_t dfu_vendor_id = 0x3293, dfu_product_id = 0x0101;

inline constexpr std::array<uint8_t, 18> dfu_device_descriptor = {
    18, 1, 0x00, 0x02, 0, 0, 0, 64,
    usb_low(dfu_vendor_id), usb_high(dfu_vendor_id), usb_low(dfu_product_id), usb_high(dfu_product_id),
    0x00, 0x03,
    1, 2, 3, 1};
inline constexpr std::array<uint8_t, 27> dfu_configuration_descriptor = {
    9, 2, 27, 0, 1, 1, 4, 0xC0, 50,
    9, 4, dfu_interface, 0, 0, 0xFE, 1, 2, 5,   // DFU mode. Its string is the memory's layout
    9, 0x21, 0x0B, 0xFF, 0, usb_low(dfu_transfer_size), usb_high(dfu_transfer_size), 0x1A, 0x01};

struct DFUStrings {
    const char* manufacturer;
    const char* product;
    const char* serial;
    const char* version;
};

template <typename Port, typename Flash>
class DFUDevice {
 public:
    constexpr explicit DFUDevice(const DFUStrings& strings) :
        strings_(strings) {}

    bool configured() const { return configuration_ != 0; }
    DFUState state() const { return state_; }
    // The host is done, and has been told so: the address it wants to leave to
    bool leaving() const { return leaving_; }
    uint32_t leave_address() const { return address_; }

    // The flash's part of a request. Not from an event of the Port.
    void work() {
        if (!work_) return;
        work_ = false;
        status_ = length_ == 0 ? DFUStatus::OK : block_ == 0 ? command()
                                                             : write(address_ + (block_ - 2) * dfu_transfer_size, data_, length_);
        state_ = status_ == DFUStatus::OK ? DFUState::DOWNLOAD_IDLE : DFUState::ERROR;
    }

    // ---- from the Port's events

    void reset() {
        configuration_ = 0;
        state_ = DFUState::IDLE;
        status_ = DFUStatus::OK;
        after_ = After::NOTHING;
        work_ = false;
        control_.reset();
        Port::open(0, Port::control);
        Port::set_address(0);
    }
    void received(int endpoint, bool setup) {
        if (endpoint == 0) control_.packet_received(setup);
    }
    void sent(int endpoint) {
        if (endpoint == 0) control_.packet_sent();
    }

 private:
    friend class USBControl<Port, DFUDevice>;
    enum class After : uint8_t { NOTHING,
                                 ADDRESS,
                                 WORK,
                                 LEAVE };

    void finished() {
        const After after = after_;
        after_ = After::NOTHING;
        if (after == After::ADDRESS) Port::set_address(usb_address_);
        if (after == After::WORK) work_ = true;
        if (after == After::LEAVE) leaving_ = true;
    }

    bool request(const USBRequest& r) {
        constexpr uint8_t in = 0x80, to_interface = 1, to_endpoint = 2, of_class = 0x20;
        enum { GET_STATUS,
               CLEAR_FEATURE,
               SET_ADDRESS       = 5,
               GET_DESCRIPTOR    = 6,
               GET_CONFIGURATION = 8,
               SET_CONFIGURATION = 9,
               GET_INTERFACE     = 10,
               SET_INTERFACE     = 11 };
        after_ = After::NOTHING;
        switch (r.type) {
            case in:
                if (r.request == GET_STATUS) return reply_bytes({1, 0});        // self powered
                if (r.request == GET_CONFIGURATION) return reply_bytes({configuration_});
                if (r.request != GET_DESCRIPTOR) return false;
                switch (r.value >> 8) {
                    case 1: return control_.reply(dfu_device_descriptor.data(), dfu_device_descriptor.size());
                    case 2: return control_.reply(dfu_configuration_descriptor.data(), dfu_configuration_descriptor.size());
                    case 3: return string(r.value & 0xFF);
                }
                return false;
            case 0:
                if (r.request == SET_ADDRESS) {
                    usb_address_ = r.value & 0x7F;
                    after_ = After::ADDRESS;
                    return control_.done();
                }
                if (r.request != SET_CONFIGURATION || r.value > 1) return false;
                configuration_ = r.value;
                if (state_ != DFUState::MANIFEST) {
                    state_ = DFUState::IDLE;
                    status_ = DFUStatus::OK;
                }
                return control_.done();
            case in | to_endpoint:                  // there is endpoint 0 only, which is never halted
                return r.request == GET_STATUS && (r.index & 0x7F) == 0 && reply_bytes({0, 0});
            case to_endpoint:
                return r.request == CLEAR_FEATURE && r.value == 0 && (r.index & 0x7F) == 0 && control_.done();
            case in | to_interface:
                if (!configured() || r.index != dfu_interface) return false;
                if (r.request == GET_INTERFACE) return reply_bytes({0});
                return r.request == GET_STATUS && reply_bytes({0, 0});
            case to_interface:
                return configured() && r.index == dfu_interface && r.value == 0 && r.request == SET_INTERFACE && control_.done();
            case in | of_class | to_interface:
            case of_class | to_interface:
                if (!configured() || r.index != dfu_interface) return false;
                return dfu(r) || stalled();
        }
        return false;
    }

    // A request that doesn't fit the state is refused, and the state is the error then
    bool stalled() {
        state_ = DFUState::ERROR;
        status_ = DFUStatus::ERR_STALLED;
        return false;
    }

    bool dfu(const USBRequest& r) {
        enum { DNLOAD = 1,
               UPLOAD,
               GETSTATUS,
               CLRSTATUS,
               GETSTATE,
               ABORT };
        const bool in = (r.type & 0x80) != 0;
        switch (r.request) {
            case DNLOAD:
                // the end may also come after a read, as of dfu-util -s <address>:<length>:leave -U
                if (in || (state_ != DFUState::IDLE && state_ != DFUState::DOWNLOAD_IDLE &&
                           !(state_ == DFUState::UPLOAD_IDLE && r.length == 0))) return false;
                block_ = r.value;
                length_ = r.length;
                if (length_ == 0) {                 // the end: after the next status
                    state_ = DFUState::MANIFEST_SYNC;
                    return control_.done();
                }
                return block_ != 1 && control_.receive(data_, sizeof(data_));
            case UPLOAD:
                if (!in || (state_ != DFUState::IDLE && state_ != DFUState::UPLOAD_IDLE)) return false;
                return upload(r.value, r.length);
            case GETSTATUS: {
                if (!in) return false;
                if (state_ == DFUState::DOWNLOAD_SYNC) {
                    state_ = DFUState::DOWNLOAD_BUSY;
                    after_ = After::WORK;
                } else if (state_ == DFUState::MANIFEST_SYNC) {
                    state_ = DFUState::MANIFEST;
                    after_ = After::LEAVE;
                }
                // status, 3 bytes of ms that the host is to sleep, state, string
                return reply_bytes({static_cast<uint8_t>(status_), 0, 0, 0, static_cast<uint8_t>(state_), 0});
            }
            case CLRSTATUS:
                if (in || state_ != DFUState::ERROR) return false;
                state_ = DFUState::IDLE;
                status_ = DFUStatus::OK;
                return control_.done();
            case GETSTATE:
                return in && reply_bytes({static_cast<uint8_t>(state_)});
            case ABORT:
                if (in || state_ == DFUState::ERROR || state_ == DFUState::MANIFEST) return false;
                state_ = DFUState::IDLE;
                return control_.done();
        }
        return false;
    }
    // The data of a DNLOAD is there
    bool received(const USBRequest&) {
        state_ = DFUState::DOWNLOAD_SYNC;
        return true;
    }

    // [address, address + length) inside [low, high)
    static bool inside(uint32_t address, uint32_t length, uint32_t low, uint32_t high) {
        return address >= low && address <= high && length <= high - address;
    }

    bool upload(uint32_t block, uint32_t length) {
        if (block == 0) {       // the commands there are
            state_ = DFUState::IDLE;
            return reply_bytes({0x00, 0x21, 0x41});
        }
        if (block == 1 || length > dfu_transfer_size) return false;
        const uint32_t address = address_ + (block - 2) * dfu_transfer_size;
        uint32_t end;
        if (inside(address, 0, Flash::base(), Flash::end())) end = Flash::end();
        else if (inside(address, 0, Flash::rom(), Flash::rom_end())) end = Flash::rom_end();
        else return false;
        const uint32_t count = length < end - address ? length : end - address;
        state_ = count < length ? DFUState::IDLE : DFUState::UPLOAD_IDLE;       // less than asked for is the end
        return control_.reply(Flash::at(address), count);
    }

    DFUStatus command() {
        uint32_t address;
        std::memcpy(&address, data_ + 1, sizeof(address));
        if (length_ != 5) return DFUStatus::ERR_TARGET;         // an erase of everything, for one: the calibration would go with it
        if (data_[0] == 0x21) {
            if (!inside(address, 1, Flash::base(), Flash::end()) && !inside(address, 1, Flash::rom(), Flash::rom_end())) return DFUStatus::ERR_ADDRESS;
            address_ = address;
            return DFUStatus::OK;
        }
        if (data_[0] != 0x41) return DFUStatus::ERR_TARGET;
        if (!inside(address, 1, Flash::application_address(), Flash::end())) return DFUStatus::ERR_ADDRESS;
        const uint32_t page = address & ~(Flash::page_size() - 1);
        if (blank(page, Flash::page_size())) return DFUStatus::OK;      // 20 us instead of 22 ms
        Flash::kick();
        return Flash::erase_page(page) == 0 ? DFUStatus::OK : DFUStatus::ERR_ERASE;
    }
    static bool blank(uint32_t address, uint32_t length) {
        const uint8_t* p = Flash::at(address);
        for (uint32_t k = 0; k < length; k += 4) {
            uint32_t word;
            std::memcpy(&word, p + k, 4);
            if (word != 0xFFFFFFFF) return false;
        }
        return true;
    }

    DFUStatus write(uint32_t address, uint8_t* data, uint32_t length) {
        if (address % Flash::word_size != 0 || !inside(address, length, Flash::application_address(), Flash::end())) return DFUStatus::ERR_ADDRESS;
        const uint32_t bytes = (length + Flash::word_size - 1) / Flash::word_size * Flash::word_size;
        for (uint32_t k = length; k < bytes; k++) data[k] = 0xFF;
        Flash::kick();
        for (uint32_t k = 0; k < bytes; k += Flash::word_size) {
            // Nothing to write is not written: the word would read as erased and yet take no
            // other data, for its ECC bits. If it is not erased the comparison below tells.
            bool empty = true;
            for (uint32_t i = 0; i < Flash::word_size; i++) empty &= data[k + i] == 0xFF;
            if (!empty && Flash::program(address + k, data + k) != 0) return DFUStatus::ERR_WRITE;
        }
        return std::memcmp(Flash::at(address), data, length) == 0 ? DFUStatus::OK : DFUStatus::ERR_VERIFY;
    }

    template <std::size_t n>
    bool reply_bytes(const uint8_t (&bytes)[n]) {
        std::memcpy(buffer_, bytes, n);
        return control_.reply(buffer_, n);
    }
    bool string(uint32_t index) {
        const char* text;
        char layout[96];
        switch (index) {
            case 0: return control_.reply(usb_language_descriptor, sizeof(usb_language_descriptor));
            case 1: text = strings_.manufacturer; break;
            case 2: text = strings_.product; break;
            case 3: text = strings_.serial; break;
            case 4: text = strings_.version; break;
            case 5: text = memory_layout(layout); break;
            default: return false;
        }
        return control_.reply(buffer_, usb_string_descriptor(text, buffer_, sizeof(buffer_)));
    }
    // What dfu-util may do where: "a" is read, "g" read, erase and write. Numbers
    // are pages times page size:
    //   @Internal Flash /0x08000000/004*002Ka,252*002Kg/0x1FFF0000/001*028Ka
    static const char* memory_layout(char* out) {
        char* p = out;
        const auto put = [&p](const char* text) {
            while (*text != 0) *p++ = *text++;
        };
        const auto decimal = [&p](uint32_t value) {
            for (uint32_t digit = 100; digit != 0; digit /= 10) *p++ = '0' + value / digit % 10;
        };
        const auto hex = [&p](uint32_t value) {
            for (int shift = 28; shift >= 0; shift -= 4) *p++ = "0123456789ABCDEF"[value >> shift & 15];
        };
        const uint32_t page = Flash::page_size(), reserved = (Flash::application_address() - Flash::base()) / page;
        put("@Internal Flash /0x");
        hex(Flash::base());
        put("/");
        decimal(reserved);
        put("*");
        decimal(page / 1024);
        put("Ka,");
        decimal((Flash::end() - Flash::base()) / page - reserved);
        put("*");
        decimal(page / 1024);
        put("Kg/0x");
        hex(Flash::rom());
        put("/001*");
        decimal((Flash::rom_end() - Flash::rom()) / 1024);
        put("Ka");
        *p = 0;
        return out;
    }

    const DFUStrings& strings_;
    USBControl<Port, DFUDevice> control_{*this};
    After after_ = After::NOTHING;
    uint8_t configuration_ = 0, usb_address_ = 0;
    DFUState state_ = DFUState::IDLE;
    DFUStatus status_ = DFUStatus::OK;
    bool work_ = false, leaving_ = false;
    uint32_t address_ = 0x08000000;     // as ST's, until the host sets one
    uint32_t block_ = 0, length_ = 0;
    // not among the members with a value, which take their room in the flash too
    alignas(8) static inline uint8_t data_[dfu_transfer_size];
    static inline uint8_t buffer_[254];
};
}
