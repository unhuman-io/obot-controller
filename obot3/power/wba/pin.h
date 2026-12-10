#pragma once
// A pin of the processor, by port letter and number, as the boards name
// theirs (../remote/board.h, ../radio/board.h). The work is port.h's.
#include "port.h"

struct Pin {
    char port;
    int number;

    void output(bool high, bool open_drain = false) const { port_pin_output(port, number, open_drain, high); }
    void input(int pull = 0) const { port_pin_input(port, number, pull); }       // pull: 0 none, 1 up, -1 down
    // an input whose every change wakes the processor and runs the application's tick (see port.h for which pins can)
    void wake(int pull = 0) const { port_pin_wake(port, number, pull); }
    void write(bool high) const { port_pin_write(port, number, high); }
    bool read() const { return port_pin_read(port, number); }
};
