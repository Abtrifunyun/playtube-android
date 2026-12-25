#include "app/phone/kit.hpp"

#include <nanovg.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>

#include "app/shell/chrome.hpp"
#include "platform/platform.hpp"
#include "ui/animation.hpp"
#include "ui/context.hpp"
#include "ui/draw.hpp"

namespace playtube::app::phone {

namespace {

struct IconEntry {
    const char* name;
    const char* path;
};

const IconEntry kIcons[] = {
#include "app/phone/icon_data.inc"
    {"shorts",
     "M17.77 10.32l-1.2-.5L18 9.06c1.84-.96 2.53-3.23 1.56-5.06s-3.24-2.53-5.07-1.56L6 6.94c-1.29.68-2.07 2.04-2 "
     "3.49.07 1.42.93 2.67 2.22 3.25.03.01 1.2.5 1.2.5L6 14.93c-1.83.97-2.53 3.24-1.56 5.07.97 1.83 3.24 2.53 5.07 "
     "1.56l8.5-4.5c1.29-.68 2.06-2.04 1.99-3.49-.07-1.42-.94-2.68-2.23-3.25z M10 14.65v-5.3L15 12l-5 2.65z"},
};

struct Step {
    char op;
    float v[6];
};

struct Shape {
    std::vector<Step> steps;
    bool hole = false;
    float area = 0;
};

class PathReader {
public:
    explicit PathReader(const char* text) : at_(text) {}

    char command() {
        skip();
        if ((*at_ >= 'a' && *at_ <= 'z') || (*at_ >= 'A' && *at_ <= 'Z')) {
            return *at_++;
        }
        return 0;
    }
    bool done() {
        skip();
        return *at_ == 0;
    }
    bool number(float& out) {
        skip();
        const char* start = at_;
        if (*at_ == '-' || *at_ == '+') {
            ++at_;
        }
        bool dot = false;
        while ((*at_ >= '0' && *at_ <= '9') || (*at_ == '.' && !dot)) {
            dot = dot || *at_ == '.';
            ++at_;
        }
        if (*at_ == 'e' || *at_ == 'E') {
            ++at_;
            if (*at_ == '-' || *at_ == '+') {
                ++at_;
            }
            while (*at_ >= '0' && *at_ <= '9') {
                ++at_;
            }
        }
        if (at_ == start) {
            return false;
        }
        out = std::strtof(std::string(start, at_).c_str(), nullptr);
        return true;
    }
    bool flag(float& out) {
        skip();
        if (*at_ != '0' && *at_ != '1') {
            return false;
        }
        out = *at_ == '1' ? 1.0f : 0.0f;
        ++at_;
        return true;
    }

private:
    void skip() {
        while (*at_ == ' ' || *at_ == ',' || *at_ == '\n' || *at_ == '\t') {
            ++at_;
        }
    }
    const char* at_;
};



void addArc(Shape& shape, float x0, float y0, float rx, float ry, float turn, bool large, bool sweep, float x1,
            float y1) {
    constexpr double kPi = 3.14159265358979;
    double a = std::fabs(static_cast<double>(rx));
    double b = std::fabs(static_cast<double>(ry));
    if (a < 1e-6 || b < 1e-6) {
        shape.steps.push_back({'L', {x1, y1, 0, 0, 0, 0}});
        return;
    }
    const double phi = static_cast<double>(turn) * kPi / 180;
    const double cosPhi = std::cos(phi);
    const double sinPhi = std::sin(phi);
    const double dx = static_cast<double>(x0 - x1) / 2;
    const double dy = static_cast<double>(y0 - y1) / 2;
    const double xp = cosPhi * dx + sinPhi * dy;
    const double yp = -sinPhi * dx + cosPhi * dy;
    const double lambda = xp * xp / (a * a) + yp * yp / (b * b);
    if (lambda > 1) {
        a *= std::sqrt(lambda);
        b *= std::sqrt(lambda);
    }
    const double num = a * a * b * b - a * a * yp * yp - b * b * xp * xp;
    const double den = a * a * yp * yp + b * b * xp * xp;
    double factor = den > 0 ? std::sqrt(std::max(0.0, num / den)) : 0;
    if (large == sweep) {
        factor = -factor;
    }
    const double cxp = factor * a * yp / b;
    const double cyp = -factor * b * xp / a;
    const double cx = cosPhi * cxp - sinPhi * cyp + static_cast<double>(x0 + x1) / 2;
    const double cy = sinPhi * cxp + cosPhi * cyp + static_cast<double>(y0 + y1) / 2;
    const double start = std::atan2((yp - cyp) / b, (xp - cxp) / a);
    double span = std::atan2((-yp - cyp) / b, (-xp - cxp) / a) - start;
    if (sweep && span < 0) {
        span += 2 * kPi;
    } else if (!sweep && span > 0) {
        span -= 2 * kPi;
    }
    const int pieces = std::max(1, static_cast<int>(std::ceil(std::fabs(span) / (kPi / 2))));
    const double each = span / pieces;
    const double k = 4.0 / 3.0 * std::tan(each / 4);
    for (int i = 0; i < pieces; ++i) {
        const double t0 = start + each * i;
        const double t1 = t0 + each;
        const auto point = [&](double x, double y) {
            return std::pair<float, float>(static_cast<float>(cx + cosPhi * a * x - sinPhi * b * y),
                                           static_cast<float>(cy + sinPhi * a * x + cosPhi * b * y));
        };
        const auto p1 = point(std::cos(t0) - k * std::sin(t0), std::sin(t0) + k * std::cos(t0));
        const auto p2 = point(std::cos(t1) + k * std::sin(t1), std::sin(t1) - k * std::cos(t1));
        const auto p3 = i + 1 == pieces ? std::pair<float, float>(x1, y1) : point(std::cos(t1), std::sin(t1));
        shape.steps.push_back({'C', {p1.first, p1.second, p2.first, p2.second, p3.first, p3.second}});
    }
}

std::vector<Shape> parsePath(const char* text) {
    std::vector<Shape> shapes;
    PathReader in(text);
    float x = 0;
    float y = 0;
    float startX = 0;
    float startY = 0;
    float lastCx = 0;
    float lastCy = 0;
    char command = 0;
    char previous = 0;
    while (!in.done()) {
        if (const char next = in.command(); next != 0) {
            command = next;
        } else if (command == 0) {
            break;
        } else if (command == 'M') {
            command = 'L';
        } else if (command == 'm') {
            command = 'l';
        }
        const bool relative = command >= 'a';
        const char op = relative ? static_cast<char>(command - 'a' + 'A') : command;
        const float ox = relative ? x : 0;
        const float oy = relative ? y : 0;
        float v[7] = {};
        if (op == 'Z') {
            x = startX;
            y = startY;
            command = 0;
            previous = 'Z';
            continue;
        }
        if (op == 'M') {
            if (!in.number(v[0]) || !in.number(v[1])) {
                break;
            }
            x = startX = ox + v[0];
            y = startY = oy + v[1];
            shapes.push_back({});
            shapes.back().steps.push_back({'M', {x, y, 0, 0, 0, 0}});
            previous = 'M';
            continue;
        }
        if (shapes.empty() || previous == 'Z') {
            shapes.push_back({});
            shapes.back().steps.push_back({'M', {x, y, 0, 0, 0, 0}});
        }
        Shape& shape = shapes.back();
        if (op == 'L') {
            if (!in.number(v[0]) || !in.number(v[1])) {
                break;
            }
            x = ox + v[0];
            y = oy + v[1];
            shape.steps.push_back({'L', {x, y, 0, 0, 0, 0}});
        } else if (op == 'H') {
            if (!in.number(v[0])) {
                break;
            }
            x = ox + v[0];
            shape.steps.push_back({'L', {x, y, 0, 0, 0, 0}});
        } else if (op == 'V') {
            if (!in.number(v[0])) {
                break;
            }
            y = oy + v[0];
            shape.steps.push_back({'L', {x, y, 0, 0, 0, 0}});
        } else if (op == 'C' || op == 'S') {
            const int first = op == 'S' ? 2 : 0;
            bool good = true;
            for (int i = first; i < 6; ++i) {
                good = good && in.number(v[i]);
            }
            if (!good) {
                break;
            }
            for (int i = first; i < 6; ++i) {
                v[i] += i % 2 == 0 ? ox : oy;
            }
            if (op == 'S') {
                const bool smooth = previous == 'C' || previous == 'S';
                v[0] = smooth ? 2 * x - lastCx : x;
                v[1] = smooth ? 2 * y - lastCy : y;
            }
            shape.steps.push_back({'C', {v[0], v[1], v[2], v[3], v[4], v[5]}});
            lastCx = v[2];
            lastCy = v[3];
            x = v[4];
            y = v[5];
        } else if (op == 'Q') {
            bool good = true;
            for (int i = 0; i < 4; ++i) {
                good = good && in.number(v[i]);
            }
            if (!good) {
                break;
            }
            const float qx = ox + v[0];
            const float qy = oy + v[1];
            const float ex = ox + v[2];
            const float ey = oy + v[3];
            shape.steps.push_back({'C',
                                   {x + 2.0f / 3 * (qx - x), y + 2.0f / 3 * (qy - y), ex + 2.0f / 3 * (qx - ex),
                                    ey + 2.0f / 3 * (qy - ey), ex, ey}});
            x = ex;
            y = ey;
        } else if (op == 'A') {
            if (!in.number(v[0]) || !in.number(v[1]) || !in.number(v[2]) || !in.flag(v[3]) || !in.flag(v[4]) ||
                !in.number(v[5]) || !in.number(v[6])) {
                break;
            }
            const float ex = ox + v[5];
            const float ey = oy + v[6];
            addArc(shape, x, y, v[0], v[1], v[2], v[3] > 0, v[4] > 0, ex, ey);
            x = ex;
            y = ey;
        } else {
            break;
        }
        previous = op;
    }
    const Shape* largest = nullptr;
    for (Shape& shape : shapes) {
        float px = 0;
        float py = 0;
        float firstX = 0;
        float firstY = 0;
        float twice = 0;
        for (const Step& step : shape.steps) {
            const float nx = step.op == 'C' ? step.v[4] : step.v[0];
            const float ny = step.op == 'C' ? step.v[5] : step.v[1];
            if (step.op == 'M') {
                firstX = nx;
                firstY = ny;
            } else if (step.op == 'C') {
                twice += px * step.v[1] - step.v[0] * py;
                twice += step.v[0] * step.v[3] - step.v[2] * step.v[1];
                twice += step.v[2] * ny - nx * step.v[3];
            } else {
                twice += px * ny - nx * py;
            }
            px = nx;
            py = ny;
        }
        twice += px * firstY - firstX * py;
        shape.area = twice;
        if (largest == nullptr || std::fabs(static_cast<double>(shape.area)) > std::fabs(static_cast<double>(largest->area))) {
            largest = &shape;
        }
    }
    for (Shape& shape : shapes) {
        shape.hole = largest != nullptr && (shape.area < 0) != (largest->area < 0);
    }
    return shapes;
}

const std::vector<Shape>& iconShapes(const std::string& name) {
    static std::map<std::string, std::vector<Shape>> cache;
    const auto found = cache.find(name);
    if (found != cache.end()) {
        return found->second;
    }
    for (const IconEntry& entry : kIcons) {
        if (name == entry.name) {
            return cache[name] = parsePath(entry.path);
        }
    }
    return cache[name];
}

constexpr float kPullTrigger = 130;

std::function<float()> gReserve;

}  // namespace

void drawIcon(NVGcontext* vg, const std::string& name, float x, float y, float size, ui::Color color) {
    const std::vector<Shape>& shapes = iconShapes(name);
    if (shapes.empty()) {
        return;
    }
    nvgSave(vg);
    nvgTranslate(vg, x, y);
    nvgScale(vg, size / 24, size / 24);
    nvgBeginPath(vg);
    for (const Shape& shape : shapes) {
        for (const Step& step : shape.steps) {
            if (step.op == 'M') {
                nvgMoveTo(vg, step.v[0], step.v[1]);
            } else if (step.op == 'L') {
                nvgLineTo(vg, step.v[0], step.v[1]);
            } else {
                nvgBezierTo(vg, step.v[0], step.v[1], step.v[2], step.v[3], step.v[4], step.v[5]);
            }
        }
        nvgClosePath(vg);
        nvgPathWinding(vg, shape.hole ? NVG_HOLE : NVG_SOLID);
    }
    nvgFillColor(vg, ui::nvgColor(color));
    nvgFill(vg);
    nvgRestore(vg);
}

ui::FontStyle text(float size, ui::FontWeight weight) { return {size, weight}; }

ui::Color faint() { return ui::withAlpha(ui::theme().text, 0x1C); }

ui::Color raised() { return ui::theme().surfaceRaised; }

void toast(const std::string& message) {
    if (ui::Application* app = ui::Application::current()) {
        app->toast(message);
    }
}

void setReserve(std::function<float()> reserve) { gReserve = std::move(reserve); }

int columnsFor(float width, float wanted) { return std::max(1, static_cast<int>(width / wanted + 0.35f)); }

Tap::Tap(std::function<void()> press, ui::Axis axis) : ui::Box(axis), onPress(std::move(press)) {
    focusable = true;
    drawsOwnFocus = true;
    crossAlign = ui::CrossAlign::Center;
    bind(platform::Action::Confirm, "", [this] {
        if (onPress) {
            const auto run = onPress;
            run();
        }
        return true;
    });
    bind(platform::Action::Options, "", [this] {
        if (!onHold) {
            return false;
        }
        const auto run = onHold;
        run();
        return true;
    });
}

IconTap::IconTap(std::string icon, std::function<void()> press, float iconSize, float box)
    : onPress(std::move(press)), icon_(std::move(icon)), iconSize_(iconSize) {
    width = ui::SizeSpec::fixed(box);
    height = ui::SizeSpec::fixed(box);
    cornerRadius = box / 2;
    focusable = true;
    drawsOwnFocus = true;
    bind(platform::Action::Confirm, "", [this] {
        if (onPress) {
            const auto run = onPress;
            run();
        }
        return true;
    });
    bind(platform::Action::Options, "", [this] {
        if (!onHold) {
            return false;
        }
        const auto run = onHold;
        run();
        return true;
    });
}

void IconTap::setIcon(const std::string& icon) {
    if (icon != icon_) {
        icon_ = icon;
        markDirty();
    }
}

void IconTap::setDot(bool dot) {
    if (dot != dot_) {
        dot_ = dot;
        markDirty();
    }
}

void IconTap::draw(NVGcontext* vg) const {
    if (plate.a > 0) {
        nvgBeginPath(vg);
        nvgCircle(vg, frame.width / 2, frame.height / 2, std::min(frame.width, frame.height) / 2);
        nvgFillColor(vg, ui::nvgColor(plate));
        nvgFill(vg);
    }
    const float x = (frame.width - iconSize_) / 2;
    const float y = (frame.height - iconSize_) / 2;
    drawIcon(vg, icon_, x, y, iconSize_, color);
    if (dot_) {
        nvgBeginPath(vg);
        nvgCircle(vg, x + iconSize_ - 4, y + 6, 8);
        nvgFillColor(vg, nvgRGB(0xFF, 0x20, 0x30));
        nvgFill(vg);
    }
}

IconPicture::IconPicture(std::string icon, float size, ui::Color tint) : color(tint), icon_(std::move(icon)) {
    width = ui::SizeSpec::fixed(size);
    height = ui::SizeSpec::fixed(size);
}

void IconPicture::setIcon(const std::string& icon) {
    if (icon != icon_) {
        icon_ = icon;
        markDirty();
    }
}

void IconPicture::draw(NVGcontext* vg) const { drawIcon(vg, icon_, 0, 0, frame.width, color); }

Chip::Chip(const std::string& label, std::function<void()> press, const std::string& icon) : Tap(std::move(press)) {
    height = ui::SizeSpec::fixed(60);
    padding = {0, 22, 0, 22};
    gap = 10;
    cornerRadius = 14;
    if (!icon.empty()) {
        icon_ = add<IconPicture>(icon, 34);
    }
    if (!label.empty()) {
        label_ = add<ui::Label>(label, text(23, ui::FontWeight::SemiBold));
    }
    refresh();
}

void Chip::setSelected(bool selected) {
    selected_ = selected;
    refresh();
}

void Chip::setLabel(const std::string& label) {
    if (label_ == nullptr) {
        label_ = add<ui::Label>(label, text(23, ui::FontWeight::SemiBold));
        refresh();
        return;
    }
    label_->setText(label);
}

void Chip::setIcon(const std::string& icon) {
    if (icon_ != nullptr) {
        icon_->setIcon(icon);
    }
}

void Chip::paint(ui::Color back, ui::Color ink) {
    background = back;
    if (label_ != nullptr) {
        label_->color = ink;
    }
    if (icon_ != nullptr) {
        icon_->color = ink;
    }
    markDirty();
}

void Chip::refresh() {
    background = selected_ ? ui::theme().text : faint();
    const ui::Color ink = selected_ ? ui::theme().background : ui::theme().text;
    if (label_ != nullptr) {
        label_->color = ink;
    }
    if (icon_ != nullptr) {
        icon_->color = ink;
    }
    markDirty();
}

HScroll::HScroll() {
    clip = true;
    touchable = true;
    width = ui::SizeSpec::fill();
    row_ = add<ui::Box>(ui::Axis::Row);
    row_->gap = 14;
    row_->crossAlign = ui::CrossAlign::Center;
    row_->padding = {0, kSide, 0, kSide};
}

ui::Size HScroll::measure(ui::Size available, ui::TextMetrics& metrics) {
    const ui::Size size = ui::resolveSize(*row_, {100000, available.height}, metrics);
    return {available.width, size.height + padding.vertical()};
}

void HScroll::layout(ui::TextMetrics& metrics) {
    const ui::Size size = ui::resolveSize(*row_, {100000, frame.height}, metrics);
    content_ = size.width;
    row_->place({0, padding.top, size.width, frame.height - padding.vertical()}, metrics);
    offset_ = std::clamp(offset_, 0.0f, std::max(0.0f, content_ - frame.width));
}

bool HScroll::acceptsDrag(bool horizontal, ui::Point at, float delta) {
    (void)at;
    (void)delta;
    return horizontal && content_ > frame.width;
}

void HScroll::dragStart(ui::Point at) {
    (void)at;
    kinetic_.stop();
}

void HScroll::dragMove(ui::Point at, ui::Point delta) {
    (void)at;
    shift(-delta.x);
}

void HScroll::dragEnd(ui::Point velocity) { kinetic_.fling(velocity.x); }

bool HScroll::shift(float delta) {
    const float wanted = offset_ + delta;
    offset_ = std::clamp(wanted, 0.0f, std::max(0.0f, content_ - frame.width));
    ui::context().redrawNextFrame = true;
    return offset_ == wanted;
}

Avatar::Avatar(float size) {
    width = ui::SizeSpec::fixed(size);
    height = ui::SizeSpec::fixed(size);
    cornerRadius = size / 2;
    drawsOwnFocus = true;
    picture_ = add<ui::ImageView>();
    picture_->width = ui::SizeSpec::fill();
    picture_->height = ui::SizeSpec::fill();
    picture_->cornerRadius = size / 2;
    picture_->placeholder = ui::Color{0, 0, 0, 0};
    bind(platform::Action::Confirm, "", [this] {
        if (onPress) {
            const auto run = onPress;
            run();
        }
        return true;
    });
}

void Avatar::show(const std::string& name, const std::string& url) {
    static const ui::Color kPlates[] = {{0x7B, 0x4B, 0x94, 255}, {0x2E, 0x7D, 0x6B, 255}, {0xB0, 0x5A, 0x2C, 255},
                                        {0x35, 0x5C, 0xA8, 255}, {0xA8, 0x3A, 0x4E, 255}, {0x5B, 0x6B, 0x2E, 255}};
    focusable = static_cast<bool>(onPress);
    letter_ = initialOf(name);
    unsigned sum = 0;
    for (const char c : name) {
        sum = sum * 31 + static_cast<unsigned char>(c);
    }
    plate_ = kPlates[sum % 6];
    picture_->setUrl(url);
    picture_->visible = !url.empty();
    markDirty();
}

void Avatar::draw(NVGcontext* vg) const {
    const float r = frame.width / 2;
    nvgBeginPath(vg);
    nvgCircle(vg, r, r, r);
    nvgFillColor(vg, ui::nvgColor(plate_));
    nvgFill(vg);
    if (!picture_->coversFrame()) {
        const float size = frame.width * 0.46f;
        nvgFontFace(vg, ui::fontFace(ui::FontWeight::SemiBold));
        nvgFontSize(vg, size);
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, nvgRGB(255, 255, 255));
        nvgText(vg, r, r + ui::middleAlignedShift(size), letter_.c_str(), nullptr);
    }
    drawChildren(vg);
}

class MenuRow::Mark : public ui::View {
public:
    Mark() {
        width = ui::SizeSpec::fixed(66);
        height = ui::SizeSpec::fixed(44);
        visible = false;
    }
    bool toggle = false;
    bool on = false;
    void draw(NVGcontext* vg) const override {
        if (!toggle) {
            if (on) {
                drawIcon(vg, "check", frame.width - 40, 2, 40, ui::theme().text);
            }
            return;
        }
        const float h = 34;
        const float y = (frame.height - h) / 2;
        nvgBeginPath(vg);
        nvgRoundedRect(vg, 0, y, frame.width, h, h / 2);
        nvgFillColor(vg, on ? nvgRGB(0x3E, 0xA6, 0xFF) : ui::nvgColor(ui::withAlpha(ui::theme().text, 0x50)));
        nvgFill(vg);
        nvgBeginPath(vg);
        nvgCircle(vg, on ? frame.width - h / 2 : h / 2, frame.height / 2, h / 2 - 4);
        nvgFillColor(vg, nvgRGB(255, 255, 255));
        nvgFill(vg);
    }
};

MenuRow::MenuRow(const std::string& icon, const std::string& title, const std::string& note,
                 std::function<void()> press)
    : Tap(std::move(press)) {
    width = ui::SizeSpec::fill();
    padding = {20, kSide + 4, 20, kSide + 4};
    gap = 26;
    if (!icon.empty()) {
        add<IconPicture>(icon, 42);
    }
    auto* texts = add<ui::Box>(ui::Axis::Column);
    texts->width = ui::SizeSpec::fill();
    texts->gap = 3;
    auto* label = texts->add<ui::Label>(title, text(26));
    label->maxLines = 2;
    label->width = ui::SizeSpec::fill();
    note_ = texts->add<ui::Label>(note, text(kMetaSize));
    note_->maxLines = 3;
    note_->width = ui::SizeSpec::fill();
    note_->color = ui::theme().textSecondary;
    note_->visible = !note.empty();
    mark_ = add<Mark>();
}

void MenuRow::setNote(const std::string& note) {
    note_->setText(note);
    note_->visible = !note.empty();
    markDirty();
}

void MenuRow::setChecked(bool checked) {
    mark_->visible = checked;
    mark_->on = checked;
    markDirty();
}

void MenuRow::setSwitch(bool on) {
    mark_->visible = true;
    mark_->toggle = true;
    mark_->on = on;
    markDirty();
}

class SheetPanel : public ui::Stack {
public:
    SheetPanel(const std::string& title, std::unique_ptr<ui::View> content, float maxPart, std::function<void()> closed,
               bool dim)
        : maxPart_(maxPart), closed_(std::move(closed)) {
        name = "sheet";
        background = ui::Color{0, 0, 0, static_cast<std::uint8_t>(dim ? 0x90 : 0)};
        hidesHints = true;
        touchable = true;
        horizontal = ui::CrossAlign::Center;
        vertical = ui::CrossAlign::End;
        panel_ = add<ui::Box>(ui::Axis::Column);
        panel_->background = raised();
        panel_->cornerRadius = 26;
        panel_->touchable = true;
        auto* handle = panel_->add<ui::Stack>();
        handle->width = ui::SizeSpec::fill();
        handle->height = ui::SizeSpec::fixed(34);
        handle->horizontal = ui::CrossAlign::Center;
        handle->vertical = ui::CrossAlign::Center;
        auto* grip = handle->add<ui::View>();
        grip->width = ui::SizeSpec::fixed(70);
        grip->height = ui::SizeSpec::fixed(7);
        grip->cornerRadius = 3.5f;
        grip->background = ui::withAlpha(ui::theme().text, 0x50);
        if (!title.empty()) {
            auto* heading = panel_->add<ui::Label>(title, text(28, ui::FontWeight::SemiBold));
            heading->maxLines = 2;
            heading->width = ui::SizeSpec::fill();
            heading->margin = {4, kSide + 4, 16, kSide + 4};
        }
        auto* list = dynamic_cast<FlexList*>(content.get());
        if (list != nullptr || content->height.mode == ui::SizeMode::Fill) {
            if (list != nullptr) {
                list->yieldsAtTop = true;
            }
            fills_ = true;
            panel_->addChild(std::move(content));
        } else {
            scroll_ = panel_->add<ui::VScroll>();
            scroll_->yieldsAtTop = true;
            scroll_->setContent(std::move(content));
            scroll_->height = ui::SizeSpec::fit();
        }
        bind(platform::Action::Back, "", [this] {
            close();
            return true;
        });
    }

    ~SheetPanel() override {
        if (ui::Application* app = ui::Application::current()) {
            app->cancelTimers(this);
        }
        if (closed_) {
            closed_();
        }
    }

    void close() {
        if (closing_) {
            return;
        }
        closing_ = true;
        ui::Animator* animator = ui::context().animator;
        ui::Application* app = ui::Application::current();
        if (animator == nullptr || app == nullptr) {
            return;
        }
        animator->animate(&panel_->shiftY, panel_->frame.height, 140, ui::Easing::EaseOutCubic, this);
        app->after(130, static_cast<const void*>(this), [] {
            if (ui::Application* current = ui::Application::current()) {
                current->closeModal();
            }
        });
    }

    bool onTap(ui::Point at) override {
        if (!panel_->absoluteFrame().contains(at)) {
            close();
        }
        return true;
    }

    bool acceptsDrag(bool horizontalDrag, ui::Point at, float delta) override {
        return !horizontalDrag && delta > 0 && panel_->absoluteFrame().contains(at);
    }
    void dragMove(ui::Point at, ui::Point delta) override {
        (void)at;
        panel_->shiftY = std::max(0.0f, panel_->shiftY + delta.y);
        ui::context().redrawNextFrame = true;
    }
    void dragEnd(ui::Point velocity) override {
        if (velocity.y > 700 || panel_->shiftY > panel_->frame.height * 0.3f) {
            close();
        } else if (ui::context().animator != nullptr) {
            ui::context().animator->animate(&panel_->shiftY, 0, 160, ui::Easing::EaseOutCubic, this);
        }
    }

protected:
    void layout(ui::TextMetrics& metrics) override {
        const ui::Viewport& view = ui::viewport();
        const bool wide = !view.portrait();
        panel_->width = wide ? ui::SizeSpec::fixed(std::min(860.0f, frame.width)) : ui::SizeSpec::fill();
        const float tallest = (frame.height - view.safe.top) * (wide ? 0.92f : maxPart_);
        panel_->padding = {0, 0, view.safe.bottom + 14, 0};
        panel_->margin.bottom = -26;
        panel_->padding.bottom += 26;
        if (fills_) {
            panel_->height = ui::SizeSpec::fixed(tallest + 26);
        } else {
            scroll_->maxHeight = tallest - 130 - view.safe.bottom;
        }
        ui::Stack::layout(metrics);
        if (!entered_ && ui::context().animator != nullptr) {
            entered_ = true;
            panel_->shiftY = panel_->frame.height;
            ui::context().animator->animate(&panel_->shiftY, 0, 210, ui::Easing::EaseOutCubic, this);
        }
    }

private:
    ui::Box* panel_ = nullptr;
    ui::VScroll* scroll_ = nullptr;
    float maxPart_;
    std::function<void()> closed_;
    bool fills_ = false;
    bool entered_ = false;
    bool closing_ = false;
};

void openSheet(const std::string& title, std::unique_ptr<ui::View> content, float maxPart,
               std::function<void()> closed, bool dim) {
    if (ui::Application* app = ui::Application::current()) {
        app->showModal(std::make_unique<SheetPanel>(title, std::move(content), maxPart, std::move(closed), dim));
    }
}

void closeSheet() {
    if (ui::Application* app = ui::Application::current(); app != nullptr && app->hasModal()) {
        app->closeModal();
    }
}

void openMenu(const std::string& title, std::vector<MenuItem> items) {
    auto column = std::make_unique<ui::Box>(ui::Axis::Column);
    column->width = ui::SizeSpec::fill();
    for (MenuItem& item : items) {
        auto* row = column->add<MenuRow>(item.icon, item.title, item.note, [action = item.action] {
            closeSheet();
            if (action) {
                action();
            }
        });
        if (item.checked) {
            row->setChecked(true);
        }
    }
    openSheet(title, std::move(column));
}

void openChoice(const std::string& title, const std::vector<std::string>& choices, int selected,
                std::function<void(int)> chosen) {
    std::vector<MenuItem> items;
    for (std::size_t i = 0; i < choices.size(); ++i) {
        const int index = static_cast<int>(i);
        items.push_back({"", choices[i], [chosen, index] { chosen(index); }, "", index == selected});
    }
    openMenu(title, std::move(items));
}

void openConfirm(const std::string& title, const std::string& message, const std::string& yes,
                 std::function<void()> action) {
    auto column = std::make_unique<ui::Box>(ui::Axis::Column);
    column->width = ui::SizeSpec::fill();
    column->padding = {0, kSide + 4, 10, kSide + 4};
    column->gap = 26;
    if (!message.empty()) {
        auto* label = column->add<ui::Label>(message, text(24));
        label->maxLines = 0;
        label->width = ui::SizeSpec::fill();
        label->color = ui::theme().textSecondary;
    }
    auto* row = column->add<ui::Box>(ui::Axis::Row);
    row->gap = 16;
    auto* go = row->add<Chip>(yes, [action = std::move(action)] {
        closeSheet();
        if (action) {
            action();
        }
    });
    go->setSelected(true);
    row->add<Chip>("Cancel", [] { closeSheet(); });
    openSheet(title, std::move(column));
}

FlexList::FlexList() {
    clip = true;
    touchable = true;
    width = ui::SizeSpec::fill();
    height = ui::SizeSpec::fill();
}

FlexList::~FlexList() = default;

void FlexList::reload(bool toTopNow) {
    stale_ = true;
    nearEndAt_ = -1;
    if (toTopNow) {
        kinetic_.stop();
        scroll_ = 0;
    }
    markDirty();
}

void FlexList::toTop() {
    kinetic_.stop();
    if (ui::context().animator != nullptr && scroll_ > 0) {
        if (scroll_ > 3000) {
            scroll_ = 3000;
        }
        ui::context().animator->animate(&scroll_, 0, 320, ui::Easing::EaseOutCubic, this);
        ui::context().redrawNextFrame = true;
    }
}

void FlexList::toEnd() {
    endWanted_ = true;
    markDirty();
}

void FlexList::setRefreshing(bool refreshing) {
    if (refreshing_ != refreshing) {
        refreshing_ = refreshing;
        if (!refreshing && ui::context().animator != nullptr) {
            ui::context().animator->animate(&pull_, 0, 200, ui::Easing::EaseOutCubic, this);
        }
        markDirty();
    }
}

ui::Point FlexList::contentOffset() const {
    return {0, -static_cast<float>(std::round(static_cast<double>(scroll_))) + pull_};
}

float FlexList::limit() const {
    const float room = bottomRoom + (reserve && gReserve ? gReserve() : 0);
    return std::max(0.0f, content_ + room - frame.height);
}

bool FlexList::acceptsDrag(bool horizontal, ui::Point at, float delta) {
    (void)at;
    if (horizontal) {
        return false;
    }
    if (delta > 0 && scroll_ <= 0 && yieldsAtTop) {
        return false;
    }
    return limit() > 0 || onRefresh;
}

void FlexList::dragStart(ui::Point at) {
    (void)at;
    kinetic_.stop();
    if (ui::context().animator != nullptr) {
        ui::context().animator->cancelTarget(&scroll_);
        ui::context().animator->cancelTarget(&pull_);
    }
}

void FlexList::dragMove(ui::Point at, ui::Point delta) {
    (void)at;
    if (onRefresh && !refreshing_ && (pull_ > 0 || (scroll_ <= 0 && delta.y > 0))) {
        pull_ = std::clamp(pull_ + delta.y * 0.5f, 0.0f, 190.0f);
        ui::context().redrawNextFrame = true;
        if (pull_ > 0) {
            return;
        }
    }
    shift(-delta.y);
}

void FlexList::dragEnd(ui::Point velocity) {
    if (pull_ > 0 && !refreshing_) {
        if (pull_ > kPullTrigger * 0.75f && onRefresh) {
            refreshing_ = true;
            platform::haptic();
            if (ui::context().animator != nullptr) {
                ui::context().animator->animate(&pull_, 90, 140, ui::Easing::EaseOutCubic, this);
            }
            onRefresh();
        } else if (ui::context().animator != nullptr) {
            ui::context().animator->animate(&pull_, 0, 180, ui::Easing::EaseOutCubic, this);
        }
        return;
    }
    kinetic_.fling(velocity.y);
}

bool FlexList::shift(float delta) {
    const float wanted = scroll_ + delta;
    scroll_ = std::clamp(wanted, 0.0f, limit());
    ui::context().redrawNextFrame = true;
    if (!stale_ && ui::context().metrics != nullptr) {
        sync(*ui::context().metrics, false);
    }
    if (onScroll) {
        const auto run = onScroll;
        run(scroll_);
    }
    return scroll_ == wanted;
}

void FlexList::measureItems(ui::TextMetrics& metrics) {
    placed_.clear();
    content_ = 0;
    if (source_ == nullptr) {
        return;
    }
    const float inner = frame.width - padding.horizontal();
    const int columns = columnsFor(inner, cardWidth);
    const float cell = (inner - columnGap * static_cast<float>(columns - 1)) / static_cast<float>(columns);
    float y = padding.top;
    int column = 0;
    float rowHeight = 0;
    const int count = source_->count();
    placed_.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        const bool wide = source_->wide(i) || columns == 1;
        const float w = wide ? inner : cell;
        const float h = source_->height(i, w, metrics);
        if (wide && column > 0) {
            y += rowHeight;
            column = 0;
            rowHeight = 0;
        }
        const float x = padding.left + (wide ? 0 : static_cast<float>(column) * (cell + columnGap));
        placed_.push_back({{x, y, w, h}, source_->kind(i)});
        if (wide) {
            y += h;
            continue;
        }
        rowHeight = std::max(rowHeight, h);
        if (++column == columns) {
            y += rowHeight;
            column = 0;
            rowHeight = 0;
        }
    }
    content_ = y + rowHeight + padding.bottom;
}

void FlexList::layout(ui::TextMetrics& metrics) {
    if (reserve) {
        padding.left = ui::viewport().safe.left;
        padding.right = ui::viewport().safe.right;
    }
    if (topInset > 0) {
        padding.top = topInset;
    }
    const bool resized = laidWidth_ != frame.width || laidHeight_ != frame.height;
    if (stale_ || resized || needsLayout()) {
        const bool rebind = stale_;
        const float part = laidWidth_ > 0 && laidWidth_ != frame.width && content_ > 0 ? scroll_ / content_ : -1;
        laidWidth_ = frame.width;
        laidHeight_ = frame.height;
        stale_ = false;
        measureItems(metrics);
        if (part >= 0) {
            scroll_ = part * content_;
        }
        scroll_ = endWanted_ ? limit() : std::clamp(scroll_, 0.0f, limit());
        endWanted_ = false;
        sync(metrics, rebind);
        for (const Live& live : live_) {
            live.view->place(placed_[static_cast<std::size_t>(live.index)].rect, metrics);
        }
    }
}

void FlexList::sync(ui::TextMetrics& metrics, bool rebind) {
    const float ahead = frame.height * 0.6f;
    const float top = scroll_ - ahead;
    const float bottom = scroll_ + frame.height + ahead;
    const auto first = std::partition_point(placed_.begin(), placed_.end(),
                                            [top](const Placed& item) { return item.rect.bottom() < top; });
    int from = static_cast<int>(first - placed_.begin());
    int to = from;
    while (to < static_cast<int>(placed_.size()) && placed_[static_cast<std::size_t>(to)].rect.y < bottom) {
        ++to;
    }
    std::vector<Live> kept;
    for (Live& live : live_) {
        const bool fits = live.index >= from && live.index < to &&
                          placed_[static_cast<std::size_t>(live.index)].kind == live.kind;
        if (fits) {
            if (rebind) {
                source_->bind(*live.view, live.index);
            }
            kept.push_back(live);
        } else {
            spares_.push_back({live.kind, release(live.view)});
        }
    }
    live_ = std::move(kept);
    for (int i = from; i < to; ++i) {
        if (viewAt(i) != nullptr) {
            continue;
        }
        const Placed& item = placed_[static_cast<std::size_t>(i)];
        std::unique_ptr<ui::View> view;
        for (auto it = spares_.begin(); it != spares_.end(); ++it) {
            if (it->kind == item.kind) {
                view = std::move(it->view);
                spares_.erase(it);
                break;
            }
        }
        if (!view) {
            view = source_->create(item.kind);
        }
        source_->bind(*view, i);
        ui::View* raw = adopt(std::move(view));
        live_.push_back({i, item.kind, raw});
        raw->place(item.rect, metrics);
    }
    if (onNearEnd && !placed_.empty() && bottom + frame.height > content_ &&
        nearEndAt_ != static_cast<int>(placed_.size())) {
        nearEndAt_ = static_cast<int>(placed_.size());
        const auto run = onNearEnd;
        run();
    }
}

ui::View* FlexList::viewAt(int index) const {
    for (const Live& live : live_) {
        if (live.index == index) {
            return live.view;
        }
    }
    return nullptr;
}

void FlexList::draw(NVGcontext* vg) const {
    drawBackground(vg);
    drawChildren(vg);
    if (pull_ > 4) {
        const float r = 26;
        const float cx = frame.width / 2;
        const float cy = topInset + pull_ - 44;
        const float turn = refreshing_ ? static_cast<float>(std::fmod(ui::context().timeMs / 160.0, 6.2831853)) : pull_ / 24.0f;
        nvgBeginPath(vg);
        nvgCircle(vg, cx, cy, r + 8);
        nvgFillColor(vg, ui::nvgColor(raised()));
        nvgFill(vg);
        nvgBeginPath(vg);
        nvgArc(vg, cx, cy, r - 8, turn, turn + 4.6f, NVG_CW);
        nvgStrokeColor(vg, ui::nvgColor(ui::theme().text));
        nvgStrokeWidth(vg, 5);
        nvgStroke(vg);
        if (refreshing_) {
            ui::context().redrawNextFrame = true;
        }
    }
}

}  // namespace playtube::app::phone
