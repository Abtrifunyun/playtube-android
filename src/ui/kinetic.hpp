#pragma once

#include <functional>

namespace playtube::ui {

class Kinetic {
public:
    explicit Kinetic(std::function<bool(float)> move);
    ~Kinetic();
    Kinetic(const Kinetic&) = delete;
    Kinetic& operator=(const Kinetic&) = delete;

    void fling(float velocity);
    bool stop();
    bool moving() const { return moving_; }

    static bool tickAll(float dtMs);

private:
    void tick(float dtMs);
    std::function<bool(float)> move_;
    float velocity_ = 0;
    bool moving_ = false;
};

}  // namespace playtube::ui
