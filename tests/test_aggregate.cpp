#include "test.hpp"

#include "vex/exec/aggregate.hpp"
#include "vex/exec/distinct_set.hpp"
#include "vex/exec/group_table.hpp"

#include <string>
#include <set>
#include <algorithm>
#include <cmath>
#include <limits>
#include <random>
#include <vector>

using vex::exec::ExactSum;

namespace {

double sum_of(const std::vector<double>& xs) {
    ExactSum s;
    for (const double x : xs) {
        s.add(x);
    }
    return s.value();
}

} // namespace

TEST_CASE("exact sum: classic cancellation and rounding cases") {
    CHECK_EQ(sum_of(std::vector<double>(10, 0.1)), 1.0);
    CHECK_EQ(sum_of({1e100, 1.0, -1e100}), 1.0);
    CHECK_EQ(sum_of({1e16, 1.0, 1e-16}), 10000000000000002.0);
    CHECK_EQ(sum_of({}), 0.0);
    CHECK_EQ(sum_of({-0.5, 0.5}), 0.0);
    // 2^53 + 1 + 1 is exactly representable as 2^53 + 2.
    CHECK_EQ(sum_of({9007199254740992.0, 1.0, 1.0}), 9007199254740994.0);
    CHECK(std::isinf(sum_of({1e308, 1e308})));
}

TEST_CASE("exact sum: independent of order and of how it is split") {
    std::mt19937_64 rng(9);
    std::uniform_real_distribution<double> mag(-30, 30);
    for (int round = 0; round < 200; ++round) {
        std::vector<double> xs(rng() % 300 + 1);
        for (auto& x : xs) {
            x = std::ldexp(static_cast<double>(rng() % 1000003) - 500000.0, static_cast<int>(mag(rng)));
        }
        const double expected = sum_of(xs);
        std::shuffle(xs.begin(), xs.end(), rng);
        CHECK_EQ(sum_of(xs), expected);

        const std::size_t cut1 = rng() % xs.size();
        const std::size_t cut2 = cut1 + rng() % (xs.size() - cut1 + 1);
        ExactSum a;
        ExactSum b;
        ExactSum c;
        for (std::size_t i = 0; i < xs.size(); ++i) {
            (i < cut1 ? a : (i < cut2 ? b : c)).add(xs[i]);
        }
        b.merge(c);
        a.merge(b);
        CHECK_EQ(a.value(), expected);
    }
}

TEST_CASE("aggregate: DistinctSet equals a set of group keys") {
    using namespace vex::exec;
    std::mt19937 rng(2027);
    for (int round = 0; round < 200; ++round) {
        std::vector<DistinctSet> sets(rng() % 5 + 1);
        std::set<std::string> want;
        const unsigned range = rng() % 3 == 0 ? 20 : 3000;
        for (unsigned i = rng() % 4000; i > 0; --i) {
            const unsigned x = rng() % range;
            const std::string text = "t" + std::to_string(x);
            Value v;
            switch (rng() % 7) {
            case 0:
                v = Value::of_string(text);
                break;
            case 1:
                v = Value::of_num(Num::of_integer(x % 2 == 0, 9007199254740992ULL + x));
                break;
            case 2:
                v = Value::of_bool(x % 2 == 0);
                break;
            case 3:
                v = Value::of_number(x % 2 == 0 ? 0.0 : -0.0);
                break;
            case 4:
                v = Value::of_string(std::string_view(text).substr(0, x % 2)); // "" and "t"
                break;
            default:
                v = Value::of_number(static_cast<double>(x) / 4 - 5);
            }
            std::string key;
            append_key(v, key);
            want.insert(key);
            sets[rng() % sets.size()].add(v);
        }
        DistinctSet total;
        for (auto& s : sets) {
            total.merge(std::move(s));
        }
        CHECK_EQ(total.size(), want.size());
    }
}
