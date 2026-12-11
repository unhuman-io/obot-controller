// A node with a serial bootloader, on the PC: for scripts/load_can.py --serial to load, in run.sh.
// It is the bootloader's own code (bootloader_load.h, bootloader_serial.h) on a flash that is an
// array, behind a pseudo terminal in place of the UART.
//
//   sim_serial <file> [application | console]
//
// prints the terminal's name, and writes the flash from the application's address on to <file>
// each time it is reset. It starts in its bootloader; with "application" it runs an application
// first, which takes ENTER; with "console" one that only knows the line "boot", as on ST's card.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <termios.h>
#include <unistd.h>
#include "../bootloader_load.h"
#include "../bootloader_relay.h"
#include "../bootloader_serial.h"
#include "test_flash.h"

using Flash = TestFlash<16, 2, 0x100000>;

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    const std::string mode = argc > 2 ? argv[2] : "bootloader";
    bool in_bootloader = mode == "bootloader";
    Flash::reset();

    const int terminal = posix_openpt(O_RDWR | O_NOCTTY);
    if (terminal < 0 || grantpt(terminal) != 0 || unlockpt(terminal) != 0) return 1;
    termios raw;
    tcgetattr(terminal, &raw);
    cfmakeraw(&raw);
    tcsetattr(terminal, TCSANOW, &raw);
    std::printf("%s\n", ptsname(terminal));
    std::fflush(stdout);

    BootloaderSerialReceiver receiver;
    std::string line;
    uint8_t byte;
    while (read(terminal, &byte, 1) == 1) {
        if (!in_bootloader && mode == "console") {      // text, and no frames
            if (byte == '\r' || byte == '\n') {
                if (line == "boot") in_bootloader = true;
                line.clear();
            } else {
                line += static_cast<char>(byte);
            }
            continue;
        }
        if (!receiver.put(byte) || receiver.kind() != BOOTLOADER_SERIAL_REQUEST) continue;
        BootloaderReply reply{};
        if (in_bootloader) {
            BootloaderRequest request;
            if (!bootloader_request_from(receiver.payload(), receiver.length(), request)) continue;
            reply.command = request.command | BOOTLOADER_REPLY;
            reply.sequence = request.sequence;
            if (bootloader_load<Flash>(request, reply)) {       // RESET: the application runs
                in_bootloader = false;
                std::FILE* file = std::fopen(argv[1], "wb");
                if (file == nullptr) return 1;
                std::fwrite(Flash::at(Flash::application_address()), 1, Flash::end() - Flash::application_address(), file);
                std::fclose(file);
            }
        } else {
            uint8_t bytes[sizeof(BootloaderRequest)];
            std::memcpy(bytes, receiver.payload(), receiver.length());
            bool enter;
            if (bootloader_application(bytes, receiver.length(), true, reply, enter) != BootloaderFor::HERE) continue;
            if (enter) in_bootloader = true;
        }
        uint8_t frame[bootloader_serial_max];
        const std::size_t n = bootloader_serial_frame(BOOTLOADER_SERIAL_REPLY, reinterpret_cast<const uint8_t*>(&reply), bootloader_reply_size(reply.length), frame);
        if (write(terminal, frame, n) != static_cast<ssize_t>(n)) return 1;
    }
    return 0;
}
