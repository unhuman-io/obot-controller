module;
#include <cstddef>
#include <cstdint>
#include <string_view>

export module power.console;
import power.messages;
import power.dock;

export {
// A console on a serial port, for a board on the bench that has no display, no
// dock and no red button (the remote's program on ST's B-WBA5M-WPAN: see
// ../remote/board.h). Lines in, text out; what a line means is decided here,
// without hardware, and tested on a PC.
//
// A radio address is written as Bluetooth tools show it, most significant
// byte first (00:80:E1:26:xx:xx), with or without the colons. In a Pairing it
// is stored as the radio wants it, least significant byte first.

// ---- text without printf -------------------------------------------------------------------
template <std::size_t N>
struct Text {
    char data[N]{};
    std::size_t length = 0;

    constexpr Text& operator<<(char c) {
        if (length < N) data[length++] = c;
        return *this;
    }
    constexpr Text& operator<<(std::string_view s) {
        for (const char c : s) *this << c;
        return *this;
    }
    constexpr Text& operator<<(const char* s) { return *this << std::string_view(s); }
    constexpr Text& operator<<(int32_t value) {
        if (value < 0) {
            *this << '-';
            return *this << static_cast<uint32_t>(-static_cast<int64_t>(value));
        }
        return *this << static_cast<uint32_t>(value);
    }
    constexpr Text& operator<<(uint32_t value) {
        char digits[10];
        int count = 0;
        do {
            digits[count++] = static_cast<char>('0' + value % 10);
            value /= 10;
        } while (value != 0);
        while (count > 0) *this << digits[--count];
        return *this;
    }
    constexpr Text& hex(uint8_t byte) {
        constexpr char digits[] = "0123456789ABCDEF";
        return *this << digits[byte >> 4] << digits[byte & 15];
    }
    // hundredths: 3840 -> 38.40
    constexpr Text& hundredths(int32_t value) {
        if (value < 0) {
            *this << '-';
            value = -value;
        }
        *this << static_cast<uint32_t>(value / 100) << '.';
        return *this << static_cast<char>('0' + value / 10 % 10) << static_cast<char>('0' + value % 10);
    }
    constexpr Text& address(const uint8_t* bytes) {
        for (int k = 5; k >= 0; k--) {
            hex(bytes[k]);
            if (k != 0) *this << ':';
        }
        return *this;
    }
    constexpr std::string_view view() const { return {data, length}; }
};

// ---- lines in ------------------------------------------------------------------------------
// Characters to a line. put() says what to send back (the echo), and `ready`
// when the line is complete: it is then in text() until the next character.
struct ConsoleLine {
    char buffer[96]{};
    std::size_t length = 0;
    bool ready = false;

    constexpr std::string_view put(char c) {
        if (ready) {
            ready = false;
            length = 0;
        }
        if (c == '\r' || c == '\n') {
            if (length == 0) return {};      // the second half of CR LF, or an empty line
            ready = true;
            return "\r\n";
        }
        if (c == 8 || c == 127) {
            if (length == 0) return {};
            length--;
            return "\b \b";
        }
        if (c < 32 || length == sizeof buffer) return {};
        buffer[length++] = c;
        return {&buffer[length - 1], 1};
    }
    constexpr std::string_view text() const { return {buffer, length}; }
};

enum class ConsoleKind : uint8_t {
    HELP,
    INFO,
    STOP,        // the red button: in, out
    WIRING,      // a wire off the red button, and back
    PAUSE,       // PAUSE pressed for a moment
    HOLD,        // PAUSE held: the robot on, or off
    DOCK,        // on the dock, off it
    CELL,        // the cell's voltage: number, in mV
    PAIR,        // peer and key
    UNPAIR,
    BEACON,      // the heartbeat on the air without a robot, and off again
    SLEEP,       // Stop mode when there is nothing to do, and not
    BOOT,        // into the bootloader, for a new program
    UNKNOWN,
};

struct ConsoleCommand {
    ConsoleKind kind = ConsoleKind::UNKNOWN;
    uint32_t number = 0;
    Pairing pairing{};
};

inline constexpr std::string_view console_help =
    "  i                     what is going on\r\n"
    "  s                     red button: in, out\r\n"
    "  w                     a wire off the red button, and back on\r\n"
    "  p                     PAUSE, pressed for a moment (as button B2)\r\n"
    "  h                     PAUSE, held: the robot on, or off\r\n"
    "  d                     on the dock, off it\r\n"
    "  c <mV>                the cell's voltage\r\n"
    "  pair <address> <key>  the robot to talk to: its radio address, the key (32 hex digits)\r\n"
    "  unpair\r\n"
    "  beacon                the heartbeat on the air without a robot (session 0), and off\r\n"
    "  sleep                 Stop mode while idle, and not (the console is deaf while asleep: B2 wakes)\r\n"
    "  boot                  into the bootloader, for a new program (scripts/load_can.py --serial)\r\n";

namespace console_detail {
constexpr int hex_digit(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
                                        : c >= 'A' && c <= 'F'   ? c - 'A' + 10
                                                                 : -1;
}
constexpr std::string_view word(std::string_view& rest) {
    while (!rest.empty() && rest.front() == ' ') rest.remove_prefix(1);
    std::size_t end = 0;
    while (end < rest.size() && rest[end] != ' ') end++;
    const std::string_view found = rest.substr(0, end);
    rest.remove_prefix(end);
    return found;
}
// `count` bytes as hex digits, colons and dashes between them allowed; false if it is anything else
constexpr bool hex_bytes(std::string_view text, uint8_t* bytes, std::size_t count) {
    std::size_t at = 0;
    for (std::size_t k = 0; k < count; k++) {
        if (k != 0 && at < text.size() && (text[at] == ':' || text[at] == '-')) at++;
        if (at + 2 > text.size()) return false;
        const int high = hex_digit(text[at]), low = hex_digit(text[at + 1]);
        if (high < 0 || low < 0) return false;
        bytes[k] = static_cast<uint8_t>(high * 16 + low);
        at += 2;
    }
    return at == text.size();
}
}  // namespace console_detail

constexpr ConsoleCommand parse_console(std::string_view line) {
    using namespace console_detail;
    ConsoleCommand command;
    const std::string_view name = word(line);
    const auto nothing_more = [&] {
        return word(line).empty();
    };
    struct Plain {
        std::string_view name;
        ConsoleKind kind;
    };
    constexpr Plain plain[] = {{"?", ConsoleKind::HELP}, {"help", ConsoleKind::HELP}, {"i", ConsoleKind::INFO}, {"s", ConsoleKind::STOP}, {"w", ConsoleKind::WIRING}, {"p", ConsoleKind::PAUSE}, {"h", ConsoleKind::HOLD}, {"d", ConsoleKind::DOCK}, {"unpair", ConsoleKind::UNPAIR}, {"beacon", ConsoleKind::BEACON}, {"sleep", ConsoleKind::SLEEP}, {"boot", ConsoleKind::BOOT}};
    for (const Plain& p : plain) {
        if (name == p.name) {
            if (nothing_more()) command.kind = p.kind;
            return command;
        }
    }
    if (name == "c") {
        const std::string_view digits = word(line);
        if (digits.empty() || digits.size() > 4 || !nothing_more()) return command;
        for (const char c : digits) {
            if (c < '0' || c > '9') return command;
            command.number = command.number * 10 + static_cast<uint32_t>(c - '0');
        }
        command.kind = ConsoleKind::CELL;
    } else if (name == "pair") {
        uint8_t address[6];
        if (!hex_bytes(word(line), address, 6) || !hex_bytes(word(line), command.pairing.key, 16) || !nothing_more()) return command;
        for (int k = 0; k < 6; k++) command.pairing.peer[k] = address[5 - k];
        command.pairing.valid = true;
        command.kind = ConsoleKind::PAIR;
    }
    return command;
}

// ---- text out ----------------------------------------------------------------------------------
constexpr std::string_view stop_switch_name(StopSwitch stop) {
    return stop == StopSwitch::RUN ? "OUT" : stop == StopSwitch::STOP ? "IN"
                                                                      : "BROKEN";
}

// the robot, as the screen would show it, in a line
template <std::size_t N>
constexpr void describe(Text<N>& text, const RobotStatus& robot) {
    text << robot_state_name(robot.state);
    if (robot.faults != 0) {
        text << " faults 0x";
        text.hex(robot.faults);
    }
    text << (robot.bus_on ? ", bus on" : ", bus off") << (robot.computer_on ? ", computer on" : ", computer off");
    text << ", battery ";
    text.hundredths(robot.battery_cv) << " V ";
    text.hundredths(robot.battery_ca) << " A";
    if (robot.battery_percent != 255) text << ' ' << static_cast<uint32_t>(robot.battery_percent) << " %";
    text << ", bus ";
    text.hundredths(robot.bus_cv) << " V" << (robot.remote_linked ? ", hears us" : ", does not hear us");
}

// what this remote says of itself in its heartbeat
template <std::size_t N>
constexpr void describe(Text<N>& text, const RemoteStatus& remote) {
    text << "red button " << stop_switch_name(remote.stop) << ", pause presses " << static_cast<uint32_t>(remote.pause_presses);
    if (remote.power_request) text << ", asking for power on / off";
    if (remote.docked) text << ", docked";
    if (remote.charging) text << ", charging";
    text << ", cell " << static_cast<uint32_t>(remote.cell_mv) << " mV (" << static_cast<uint32_t>(remote.cell_level) << " of 5)";
}
}
