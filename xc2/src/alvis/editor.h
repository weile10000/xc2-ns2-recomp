// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <optional>

// Shared by title adapters. No guest addresses, file offsets, UI or engine types.
namespace alvis {
enum class Title { XC1, XC2, XC3 };
enum class Field { Currency };
struct Spec {
    Title title;
    Field field;
    uint32_t maximum;
};
struct Sample {
    Spec spec;
    uint64_t epoch; // adapter-owned, changes on load / world or object replacement
    uint32_t value;
    bool writable;
};
struct Change {
    Sample before;
    uint32_t target;
    bool undo;
};
enum class Result { Idle, Confirm, Pending, Applied, Restored, Expired, Failed };

class Editor {
    std::optional<Change> plan_, inverse_;
    Result status_ = Result::Idle;

    static bool matches(const Sample& a, const Sample& b) {
        return a.epoch && a.epoch == b.epoch && a.spec.title == b.spec.title &&
               a.spec.field == b.spec.field && a.spec.maximum == b.spec.maximum &&
               a.value == b.value && b.value <= b.spec.maximum;
    }
public:
    Result status() const { return status_; }
    const auto& plan() const { return plan_; }
    const auto& inverse() const { return inverse_; }
    void cancel() {
        plan_.reset();
        status_ = Result::Idle;
    }
    bool preview(Sample current, uint32_t target, bool undo = false) {
        if (plan_ || !current.writable || !matches(current, current) ||
            target > current.spec.maximum || target == current.value) return false;
        if (undo && (!inverse_ || !matches(inverse_->before, current) ||
                     inverse_->target != target)) return false;
        plan_ = Change{current, target, undo};
        status_ = Result::Confirm;
        return true;
    }
    void confirm() {
        if (status_ == Result::Confirm) status_ = Result::Pending;
    }
    // Only the owning game thread may call this. Adapter must compare, write once
    // and read back before reporting success. Never retry a rejected request.
    template<class Commit>
    void tick(Sample now, Commit commit) {
        if (inverse_ && !matches(inverse_->before, now)) inverse_.reset();
        if (!plan_) return;
        const auto change = *plan_;
        if (!now.writable || !matches(change.before, now)) {
            cancel();
            status_ = Result::Expired;
            return;
        }
        if (status_ != Result::Pending) return;
        plan_.reset();
        inverse_.reset();
        if (!commit(now.value, change.target)) {
            status_ = Result::Failed;
            return;
        }
        status_ = change.undo ? Result::Restored : Result::Applied;
        if (!change.undo) {
            now.value = change.target;
            inverse_ = Change{now, change.before.value, true};
        }
    }
};
} // namespace alvis
