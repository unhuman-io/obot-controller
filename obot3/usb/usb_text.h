#pragma once
#include <cstdint>
#include <cstring>
#include "../motorlib/task.h"
#include "../motorlib/motor_messages/motor_messages.h"
#include "../motorlib/long_request.h"
#include "../text_api.h"

// The text api over the USB device (usb_device.cppm) for an application: a
// request comes in with the interrupt, usb_text_received(), and is served in
// the background by usb_text_task(). Included by one source file.
//
//   request(text, out)     the application's answer to a request
//   time_us(text)          how long that takes at the most, if it is more than
//                          the 10 ms that a host waits without being told, or 0

struct USBTextPacket {
    uint8_t data[64];
    uint32_t length;
    volatile bool pending;
};
inline USBTextPacket usb_text_packet;      // one: a host waits for the answer to a packet before it sends the next

inline void usb_text_received(const uint8_t* data, uint32_t length) {
    std::memcpy(usb_text_packet.data, data, length);
    usb_text_packet.length = length;
    usb_text_packet.pending = true;
}

inline char usb_text_reply[MAX_API_DATA_SIZE];
inline LongRequest usb_long_request;

// With the USB interrupt off, see USBDevice::send_text
template <typename Device>
void usb_send_to_host(Device& usb, const void* data, uint32_t length) {
    NVIC_DisableIRQ(USB_LP_IRQn);
    usb.send_text(data, length);
    NVIC_EnableIRQ(USB_LP_IRQn);
}

// An answer that starts with a 0 is no text: it goes as a long packet, with a header in front
template <typename Device>
void usb_text_send(Device& usb, const char* data, uint32_t length) {
    static struct {
        APIControlPacket header;
        char data[sizeof(APIControlPacket)];
    } packet;
    if (length == sizeof(packet.data) && data[0] == 0) {
        packet.header = {.control_packet_id = 0, .type = LONG_PACKET, .long_packet = {.total_length = sizeof(packet.data), .packet_number = 1}};
        std::memcpy(packet.data, data, length);
        usb_send_to_host(usb, &packet, sizeof(packet));
    } else {
        if (data != usb_text_reply) std::memcpy(usb_text_reply, data, length);
        usb_send_to_host(usb, usb_text_reply, length);
    }
}

// One request after the other. A reply that is still there when the next
// request comes is one that its host has given up.
template <typename Port, typename Device>
GlobalTask<void, 1, 240> usb_text_task(CycleScheduler& sched, Device& usb, void (*request)(const char*, TextOut&), uint32_t (*time_us)(const char*)) {
    while (true) {
        co_await sched.when([] { return static_cast<bool>(usb_text_packet.pending); });
        while (!usb.cancel_text()) co_await sched.async_delay_us(Port::packet_time_us);
        static char packet[65];
        NVIC_DisableIRQ(USB_LP_IRQn);
        const uint32_t length = usb_text_packet.length;
        std::memcpy(packet, usb_text_packet.data, length);
        usb_text_packet.pending = false;
        NVIC_EnableIRQ(USB_LP_IRQn);
        packet[length] = 0;
        bool answered = false;
        const char* text = usb_long_request.receive(packet, length, [&](const char* data, uint16_t size) {
            usb_text_send(usb, data, size);
            answered = true;
        });
        if (answered || (text != packet && text[0] == 0)) continue;
        if (const uint32_t time = time_us(text); time != 0) {
            // a packet of its own, which the host has to have before the cpu is busy
            static APIControlPacket wait;
            wait = {.control_packet_id = 0, .type = TIMEOUT_REQUEST, .timeout_request = {time}};
            usb_send_to_host(usb, &wait, sizeof(wait));
            for (int i = 0; i < 100 && usb.text_busy(); i++) co_await sched.async_delay_us(100);
            while (!usb.cancel_text()) co_await sched.async_delay_us(Port::packet_time_us);
        }
        TextOut out(usb_text_reply, sizeof(usb_text_reply));
        request(text, out);
        usb_text_send(usb, usb_text_reply, out.length());
    }
}
