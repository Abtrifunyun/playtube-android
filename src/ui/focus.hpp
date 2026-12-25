#pragma once

#include <vector>

#include "ui/view.hpp"

namespace playtube::ui {

class FocusManager {
public:
    View* focused() const { return focused_; }
    View* scope() const { return scope_; }
    void setScope(View* scope) { scope_ = scope; }
    void setQuiet(bool quiet);
    bool quiet() const { return quiet_; }
    bool focus(View* view);
    bool move(Direction direction);
    void forget(View* view);
    // Bindings of the focused view and its ancestors up to (and including) the scope, innermost first
    std::vector<const ActionBinding*> actionChain() const;
    // Runs the first binding for `action`; directions without a binding move the focus.
    bool dispatch(platform::Action action);

private:
    View* focused_ = nullptr;
    View* scope_ = nullptr;
    bool quiet_ = false;
};

}  // namespace playtube::ui
