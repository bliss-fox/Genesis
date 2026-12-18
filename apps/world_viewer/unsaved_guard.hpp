#pragma once
#include <optional>

namespace genesis {

enum class GuardAction {
    close_window,
    open_work,
    new_part
};

inline constexpr const char* guard_action_name(GuardAction a) noexcept {
    switch (a) {
    case GuardAction::close_window: return "close_window";
    case GuardAction::open_work: return "open_work";
    case GuardAction::new_part: return "new_part";
    }
    return "unknown";
}

enum class GuardDecision {
    proceed_now,
    show_prompt,
    blocked_duplicate
};

// Shared unsaved-work protection state machine for Close, Open, and New Part.
// Once a confirmation prompt or save-and-proceed flow is active, any duplicate
// or competing trigger (e.g. a second WM_CLOSE) is strictly blocked without
// bypassing confirmation or overwriting the pending action.
struct UnsavedGuard {
    std::optional<GuardAction> pending;
    bool saving = false;

    bool active() const noexcept { return pending.has_value(); }

    GuardDecision request(GuardAction action, bool has_unsaved) noexcept {
        if (pending.has_value() || saving) {
            return GuardDecision::blocked_duplicate;
        }
        if (has_unsaved) {
            pending = action;
            return GuardDecision::show_prompt;
        }
        return GuardDecision::proceed_now;
    }

    std::optional<GuardAction> cancel() noexcept {
        if (!pending.has_value() || saving) return std::nullopt;
        const auto a = *pending;
        pending.reset();
        return a;
    }

    std::optional<GuardAction> discard() noexcept {
        if (!pending.has_value() || saving) return std::nullopt;
        const auto a = *pending;
        pending.reset();
        return a;
    }

    std::optional<GuardAction> begin_save() noexcept {
        if (!pending.has_value() || saving) return std::nullopt;
        saving = true;
        return *pending;
    }

    std::optional<GuardAction> finish_save(bool save_succeeded, bool still_has_unsaved) noexcept {
        if (!saving) return std::nullopt;
        saving = false;
        const auto a = pending;
        pending.reset();
        if (save_succeeded && !still_has_unsaved) return a;
        return std::nullopt;
    }
};

}  // namespace genesis
