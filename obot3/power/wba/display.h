#pragma once
// The Sharp memory LCD on SPI3, for both radio firmwares: the status screen,
// only the lines that changed, and the polarity flip the display wants at
// least once a second (see power.frame). The board's table has the pins: the
// SPI's two, chip select (active HIGH) and DISP, both outputs that start low.
#include <cstddef>
#include <cstdint>
import power.frame;
import power.screen;
import power.wba_gpio;
import power.wba_spi;

// least significant bit first, 1 MHz, the clock idle low and data taken on its rising edge
inline constexpr SPIInit lcd_bus{.instance = 3, .divide_log2 = 5, .lsb_first = true};

struct Display {
    Pin select{};
    Frame frame;
    LcdShadow shadow;
    bool vcom = false;
    uint32_t flipped_ms = 0;
    ScreenData shown{};
    bool drawn = false;

    // DISP is low until here: the glass is blank until its memory is
    void start(Pin select_pin, Pin disp_pin) {
        uint8_t bytes[2];
        select = select_pin;
        device_spi_config<lcd_bus>();
        send(bytes, lcd_clear(vcom, bytes));
        disp_pin.write(true);
        frame.clear();
        shadow.sent(frame, {0, lcd_height - 1});
        shadow.known = true;
    }

    // every tick: draws when what is to be seen has changed, and twice a second for the flip
    void update(const ScreenData& data, uint32_t now_ms) {
        const bool same = drawn && data.robot == shown.robot && data.remote == shown.remote && data.linked == shown.linked;
        if (same && now_ms - flipped_ms < 500) return;
        show(data, now_ms);
        shown = data;
        drawn = true;
    }

    void show(const ScreenData& data, uint32_t now_ms) {
        static uint8_t bytes[lcd_transfer_max];
        draw_screen(frame, data);
        flip(now_ms);
        bool sent = false;
        for (LcdShadow::Run run = shadow.next(frame); !run.empty(); run = shadow.next(frame, run.last + 1)) {
            send(bytes, lcd_lines(frame, run.first, run.last, vcom, bytes));
            shadow.sent(frame, run);
            sent = true;
        }
        if (!sent && flipped_ms == now_ms) send(bytes, lcd_hold(vcom, bytes));     // nothing to draw: the flip alone
    }

 private:
    // the display wants its chip select up 6 us before the clock and 2 us after
    static void short_wait() {
        for (int k = 0; k < 400; k++) __asm__ volatile("");     // a cycle or more each: 12 us or more at 32 MHz
    }
    void send(const uint8_t* data, std::size_t length) {
        select.write(true);
        short_wait();
        spi_write<lcd_bus>(data, length);
        short_wait();
        select.write(false);
    }

    void flip(uint32_t now_ms) {
        if (now_ms - flipped_ms < 500) return;
        vcom = !vcom;
        flipped_ms = now_ms;
    }
};
