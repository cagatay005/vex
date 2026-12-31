#include "vex/exec/aggregate.hpp"

#include "vex/exec/group_table.hpp"

#include <cmath>
#include <utility>

namespace vex::exec {

void ExactSum::add(double x) {
    naive_ += x;
    if (!overflow_) {
        add_exact(x);
    }
}

void ExactSum::add(const Num& x) {
    if (x.wide == 0) {
        add(x.value);
        return;
    }
    // A 64-bit magnitude splits into two doubles that are both exact.
    const double hi = static_cast<double>(x.wide >> 32) * 4294967296.0;
    const double lo = static_cast<double>(x.wide & 0xffffffffu);
    add(x.value < 0 ? -hi : hi);
    add(x.value < 0 ? -lo : lo);
}

Num ExactSum::num() const {
    constexpr double kTwo64 = 18446744073709551616.0;
    const double total = value();
    if (overflow_ || !(std::fabs(total) <= kTwo64)) {
        return Num::of_double(total);
    }
    // The partials add up exactly to the sum. If all are integers, adding them
    // modulo 2^64 gives the exact sum, whose sign is the sign of `total`.
    std::uint64_t acc = 0;
    for (const double p : partials_) {
        const double m = std::fabs(p);
        if (m != std::floor(m)) {
            return Num::of_double(total);
        }
        // fmod is exact, so this is |p| modulo 2^64 even for |p| >= 2^64.
        const auto u = static_cast<std::uint64_t>(std::fmod(m, kTwo64));
        acc = p < 0 ? acc - u : acc + u;
    }
    const bool negative = total < 0;
    const std::uint64_t magnitude = negative ? std::uint64_t{0} - acc : acc;
    // `total` is the sum rounded to a double, so the exact magnitude is within 2048
    // of it. Below 2^64 the modular sum is the sum itself. At exactly 2^64 the sum
    // may lie just below 2^64 (then the modular sum is large) or above it.
    if (std::fabs(total) == kTwo64 && magnitude < (std::uint64_t{1} << 63)) {
        return Num::of_double(total);
    }
    return Num::of_integer(negative, magnitude);
}

void ExactSum::add_exact(double x) {
    std::size_t i = 0;
    for (std::size_t j = 0; j < partials_.size(); ++j) {
        double y = partials_[j];
        if (std::fabs(x) < std::fabs(y)) {
            std::swap(x, y);
        }
        const double hi = x + y;
        const double lo = y - (hi - x);
        if (lo != 0.0) {
            partials_[i++] = lo;
        }
        x = hi;
    }
    partials_.resize(i);
    if (!std::isfinite(x)) {
        overflow_ = true;
        return;
    }
    if (x != 0.0) {
        partials_.push_back(x);
    }
}

void ExactSum::merge(const ExactSum& other) {
    naive_ += other.naive_;
    overflow_ = overflow_ || other.overflow_;
    // The partials sum exactly to the other side's total, so adding them one by
    // one gives the exact grand total.
    for (std::size_t i = 0; i < other.partials_.size() && !overflow_; ++i) {
        add_exact(other.partials_[i]);
    }
}

double ExactSum::value() const {
    if (overflow_) {
        return naive_;
    }
    std::size_t n = partials_.size();
    if (n == 0) {
        return 0.0;
    }
    double hi = partials_[--n];
    double lo = 0.0;
    while (n > 0) {
        const double x = hi;
        const double y = partials_[--n];
        hi = x + y;
        const double yr = hi - x;
        lo = y - yr;
        if (lo != 0.0) {
            break;
        }
    }
    // Round half to even when the remaining partials push past a tie.
    if (n > 0 && ((lo < 0.0 && partials_[n - 1] < 0.0) || (lo > 0.0 && partials_[n - 1] > 0.0))) {
        const double y = lo * 2.0;
        const double x = hi + y;
        const double yr = x - hi;
        if (y == yr) {
            hi = x;
        }
    }
    return hi;
}

namespace {

void add_distinct(AggState& s, const Value& v) {
    if (!s.distinct) {
        s.distinct = std::make_unique<std::unordered_set<std::string>>();
    }
    thread_local std::string key;
    key.clear();
    append_key(v, key);
    if (s.distinct->find(key) == s.distinct->end()) {
        s.distinct->insert(key);
    }
}

} // namespace

void agg_update_number(AggregateFunc func, AggState& s, const Num& x) {
    switch (func) {
    case AggregateFunc::CountDistinct:
        add_distinct(s, Value::of_num(x));
        return;
    case AggregateFunc::Count:
        ++s.count;
        return;
    case AggregateFunc::Sum:
    case AggregateFunc::Avg:
        ++s.count;
        s.sum.add(x);
        return;
    case AggregateFunc::Min:
    case AggregateFunc::Max:
        if (!s.has_number) {
            s.has_number = true;
            s.min_number = x;
            s.max_number = x;
        } else {
            if (compare_num(x, s.min_number) < 0) {
                s.min_number = x;
            }
            if (compare_num(x, s.max_number) > 0) {
                s.max_number = x;
            }
        }
        ++s.count;
        return;
    }
}

void agg_update(AggregateFunc func, AggState& s, const Value& v) {
    if (v.type == Type::Null) {
        return;
    }
    if (func == AggregateFunc::Count) {
        ++s.count;
        return;
    }
    if (func == AggregateFunc::CountDistinct) {
        add_distinct(s, v);
        return;
    }
    Num x;
    if (to_num(v, x)) {
        agg_update_number(func, s, x);
        return;
    }
    if ((func == AggregateFunc::Min || func == AggregateFunc::Max) && v.type == Type::String) {
        if (!s.has_string) {
            s.has_string = true;
            s.min_string.assign(v.text);
            s.max_string.assign(v.text);
        } else {
            if (v.text < std::string_view(s.min_string)) {
                s.min_string.assign(v.text);
            }
            if (v.text > std::string_view(s.max_string)) {
                s.max_string.assign(v.text);
            }
        }
    }
}

void agg_merge(AggregateFunc func, AggState& into, AggState&& from) {
    if (func == AggregateFunc::CountDistinct) {
        if (from.distinct && into.distinct) {
            if (from.distinct->size() > into.distinct->size()) {
                std::swap(from.distinct, into.distinct);
            }
            into.distinct->merge(*from.distinct);
        } else if (from.distinct) {
            into.distinct = std::move(from.distinct);
        }
        return;
    }
    into.count += from.count;
    if (func == AggregateFunc::Sum || func == AggregateFunc::Avg) {
        into.sum.merge(from.sum);
        return;
    }
    if (func == AggregateFunc::Min || func == AggregateFunc::Max) {
        if (from.has_number) {
            if (!into.has_number) {
                into.has_number = true;
                into.min_number = from.min_number;
                into.max_number = from.max_number;
            } else {
                if (compare_num(from.min_number, into.min_number) < 0) {
                    into.min_number = from.min_number;
                }
                if (compare_num(from.max_number, into.max_number) > 0) {
                    into.max_number = from.max_number;
                }
            }
        }
        if (from.has_string) {
            if (!into.has_string) {
                into.has_string = true;
                into.min_string = from.min_string;
                into.max_string = from.max_string;
            } else {
                if (from.min_string < into.min_string) {
                    into.min_string = from.min_string;
                }
                if (from.max_string > into.max_string) {
                    into.max_string = from.max_string;
                }
            }
        }
    }
}

Cell agg_finalize(AggregateFunc func, const AggState& s) {
    Cell c;
    switch (func) {
    case AggregateFunc::Count:
        c.type = Type::Number;
        c.number = static_cast<double>(s.count);
        return c;
    case AggregateFunc::CountDistinct:
        c.type = Type::Number;
        c.number = s.distinct ? static_cast<double>(s.distinct->size()) : 0.0;
        return c;
    case AggregateFunc::Sum:
        if (s.count > 0) {
            const Num total = s.sum.num();
            c.type = Type::Number;
            c.number = total.value;
            c.wide = total.wide;
        }
        return c;
    case AggregateFunc::Avg:
        if (s.count > 0) {
            const Num avg = Num::of_double(s.sum.value() / static_cast<double>(s.count));
            c.type = Type::Number;
            c.number = avg.value;
            c.wide = avg.wide;
        }
        return c;
    case AggregateFunc::Min:
    case AggregateFunc::Max:
        if (s.has_number) {
            const Num& n = func == AggregateFunc::Min ? s.min_number : s.max_number;
            c.type = Type::Number;
            c.number = n.value;
            c.wide = n.wide;
        } else if (s.has_string) {
            c.type = Type::String;
            c.text = func == AggregateFunc::Min ? s.min_string : s.max_string;
        }
        return c;
    }
    return c;
}

} // namespace vex::exec
