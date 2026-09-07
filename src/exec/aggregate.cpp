#include "vex/exec/aggregate.hpp"

#include <cmath>

namespace vex::exec {

void ExactSum::add(double x) {
    naive_ += x;
    if (!overflow_) {
        add_exact(x);
    }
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

void agg_update_number(AggregateFunc func, AggState& s, double x) {
    switch (func) {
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
            if (x < s.min_number) {
                s.min_number = x;
            }
            if (x > s.max_number) {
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
    double x;
    if (to_number(v, x)) {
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

void agg_merge(AggregateFunc func, AggState& into, const AggState& from) {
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
                into.min_number = from.min_number < into.min_number ? from.min_number : into.min_number;
                into.max_number = from.max_number > into.max_number ? from.max_number : into.max_number;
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
    case AggregateFunc::Sum:
        if (s.count > 0) {
            c.type = Type::Number;
            c.number = s.sum.value();
        }
        return c;
    case AggregateFunc::Avg:
        if (s.count > 0) {
            c.type = Type::Number;
            c.number = s.sum.value() / static_cast<double>(s.count);
        }
        return c;
    case AggregateFunc::Min:
    case AggregateFunc::Max:
        if (s.has_number) {
            c.type = Type::Number;
            c.number = func == AggregateFunc::Min ? s.min_number : s.max_number;
        } else if (s.has_string) {
            c.type = Type::String;
            c.text = func == AggregateFunc::Min ? s.min_string : s.max_string;
        }
        return c;
    }
    return c;
}

} // namespace vex::exec
