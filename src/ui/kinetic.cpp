#include "ui/kinetic.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace playtube::ui {

namespace {

constexpr float kTauMs = 420;
constexpr float kMinVelocity = 40;
constexpr float kMaxVelocity = 9000;

std::vector<Kinetic*>& all() {
    static std::vector<Kinetic*> list;
    return list;
}

}  // namespace

Kinetic::Kinetic(std::function<bool(float)> move) : move_(std::move(move)) { all().push_back(this); }

Kinetic::~Kinetic() {
    auto& list = all();
    list.erase(std::remove(list.begin(), list.end(), this), list.end());
}

void Kinetic::fling(float velocity) {
    velocity_ = std::clamp(velocity, -kMaxVelocity, kMaxVelocity);
    moving_ = velocity_ > kMinVelocity || velocity_ < -kMinVelocity;
}

bool Kinetic::stop() {
    const bool was = moving_;
    moving_ = false;
    velocity_ = 0;
    return was;
}

void Kinetic::tick(float dtMs) {
    const float decay = static_cast<float>(std::exp(static_cast<double>(-dtMs / kTauMs)));
    const float delta = velocity_ * (kTauMs / 1000.0f) * (1 - decay);
    velocity_ *= decay;
    if (!move_(delta) || (velocity_ < kMinVelocity && velocity_ > -kMinVelocity)) {
        moving_ = false;
        velocity_ = 0;
    }
}

bool Kinetic::tickAll(float dtMs) {
    bool any = false;
    const std::vector<Kinetic*> list = all();
    for (Kinetic* kinetic : list) {
        if (kinetic->moving_) {
            any = true;
            kinetic->tick(dtMs);
        }
    }
    return any;
}

}  // namespace playtube::ui
