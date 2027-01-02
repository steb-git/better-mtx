#pragma once
#include <cstdint>
#include <deque>

// Three native ticks down, three up, including between identical wheel notches.
class MenuPresses {
    std::deque<uint32_t> buttons;
    unsigned start = 0;
public:
    bool Empty() const { return buttons.empty(); }
    void Clear() { buttons.clear(); }
    void Press(uint32_t button, unsigned tick) {
        if (Empty()) start = tick;
        if (buttons.size() < 4) buttons.push_back(button);
    }
    uint32_t Poll(unsigned tick) {
        if (Empty()) return 0;
        if (tick - start >= 6) {
            buttons.pop_front();
            if (Empty()) return 0;
            start = tick;
        }
        return tick - start < 3 ? buttons.front() : 0;
    }
};
