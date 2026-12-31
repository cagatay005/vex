#include "vex/csv/csv.hpp"

#include "vex/simd/newline.hpp"

#include <algorithm>
#include <cstring>

namespace vex::csv {

namespace {

const char* find(const char* p, const char* end, char c) noexcept {
    if (p == end) {
        return end;
    }
    const void* hit = std::memchr(p, c, static_cast<std::size_t>(end - p));
    return hit != nullptr ? static_cast<const char*>(hit) : end;
}

const char* line_start(const char* begin, const char* p) noexcept {
    while (p > begin && p[-1] != '\n') {
        --p;
    }
    return p;
}

enum class Quoted { Closed, Unterminated, NeedMore };

// `p` is just after an opening quote; `close` becomes the position of the closing one.
Quoted find_close(const char* p, const char* end, bool at_end, const char*& close) noexcept {
    const bool capped = static_cast<std::size_t>(end - p) > kMaxQuoted;
    const char* const limit = capped ? p + kMaxQuoted : end;
    while (p < limit) {
        const char* q = find(p, limit, '"');
        if (q == limit) {
            break;
        }
        if (q + 1 < end && q[1] == '"') {
            p = q + 2;
            continue;
        }
        close = q;
        return Quoted::Closed;
    }
    return capped || at_end ? Quoted::Unterminated : Quoted::NeedMore;
}

// End of the record that starts at `p` (just after its newline, or `end`). Returns
// null if that depends on text after `end`; never does so with `at_end`.
const char* record_end(const char* p, const char* end, char delimiter, bool at_end) noexcept {
    const char* const open_end = at_end ? end : nullptr;
    while (true) { // at the start of a field
        if (p < end && *p == '"') {
            const char* close = nullptr;
            switch (find_close(p + 1, end, at_end, close)) {
            case Quoted::NeedMore:
                return nullptr;
            case Quoted::Unterminated: {
                const char* nl = find(p, end, '\n');
                return nl < end ? nl + 1 : open_end;
            }
            case Quoted::Closed:
                p = close + 1;
                break;
            }
        }
        while (p < end && *p != delimiter && *p != '\n') {
            ++p;
        }
        if (p == end) {
            return open_end;
        }
        if (*p++ == '\n') {
            return p;
        }
    }
}

// End of the header: the first newline outside quotes. The delimiter is not known
// yet, so every quote counts.
const char* header_end(const char* p, const char* end, bool at_end) noexcept {
    bool inside = false;
    const char* first_newline = nullptr;
    for (const char* q = p; q < end; ++q) {
        if (*q == '"') {
            inside = !inside;
        } else if (*q == '\n') {
            if (!inside) {
                return q + 1;
            }
            if (first_newline == nullptr) {
                first_newline = q + 1;
            }
        }
        if (first_newline != nullptr && static_cast<std::size_t>(q - p) > kMaxQuoted) {
            return first_newline;
        }
    }
    if (!at_end) {
        return nullptr;
    }
    return first_newline != nullptr ? first_newline : end;
}

char detect_delimiter(std::string_view header) noexcept {
    constexpr char kCandidates[] = {',', ';', '\t', '|'};
    std::size_t counts[4] = {};
    bool inside = false;
    for (const char c : header) {
        if (c == '"') {
            inside = !inside;
        }
        for (std::size_t i = 0; i < 4 && !inside; ++i) {
            counts[i] += c == kCandidates[i] ? 1 : 0;
        }
    }
    return kCandidates[std::max_element(counts, counts + 4) - counts]; // first on a tie
}

std::string_view trim_line_end(const char* begin, const char* end) noexcept {
    if (end > begin && end[-1] == '\n') {
        --end;
    }
    if (end > begin && end[-1] == '\r') {
        --end;
    }
    return {begin, static_cast<std::size_t>(end - begin)};
}

// Calls fn(field) for every field; false if the record is malformed.
template <typename Fn>
bool each_field(std::string_view record, char delimiter, Fn&& fn) {
    const char* p = record.data();
    const char* const end = p + record.size();
    while (true) {
        RawField field;
        field.present = true;
        if (p < end && *p == '"') {
            const char* const begin = ++p;
            while (true) {
                p = find(p, end, '"');
                if (p == end) {
                    return false; // unterminated
                }
                if (p + 1 < end && p[1] == '"') {
                    field.escaped = true;
                    p += 2;
                    continue;
                }
                break;
            }
            field.quoted = true;
            field.text = std::string_view(begin, static_cast<std::size_t>(p - begin));
            ++p;
            if (p < end && *p != delimiter) {
                return false; // text after the closing quote
            }
        } else {
            const char* const begin = p;
            while (p < end && *p != delimiter) {
                ++p;
            }
            field.text = std::string_view(begin, static_cast<std::size_t>(p - begin));
        }
        if (!fn(field)) {
            return false;
        }
        if (p == end) {
            return true;
        }
        ++p; // a delimiter at the very end is followed by one more, empty field
    }
}

} // namespace

bool read_header(std::string_view text, bool at_end, char delimiter, Header& out) {
    const char* const begin = text.data();
    const char* const end = begin + text.size();
    const char* p = begin;
    while (p < end && (*p == '\n' || *p == '\r')) {
        ++p; // blank lines before the header
    }
    const char* const stop = header_end(p, end, at_end);
    if (stop == nullptr) {
        return false;
    }
    out = Header{};
    out.length = static_cast<std::size_t>(stop - begin);
    const std::string_view record = trim_line_end(p, stop);
    out.delimiter = delimiter != '\0' ? delimiter : detect_delimiter(record);
    if (record.empty()) {
        return true;
    }
    std::vector<std::string> names;
    (void)each_field(record, out.delimiter, [&](const RawField& field) {
        std::string name;
        unescape(field.text, name);
        names.push_back(std::move(name));
        return true;
    });
    for (std::size_t i = 0; i < names.size(); ++i) {
        const std::string base = names[i].empty() ? "column" + std::to_string(i + 1) : names[i];
        std::string name = base;
        // Avoid later original names too: "x,x,x_2" must keep its own x_2.
        for (int n = 2;; ++n) {
            const bool taken =
                std::find(out.columns.begin(), out.columns.end(), name) != out.columns.end() ||
                (name != names[i] && std::find(names.begin(), names.end(), name) != names.end());
            if (!taken) {
                break;
            }
            name = base + "_" + std::to_string(n);
        }
        out.columns.push_back(std::move(name));
    }
    return true;
}

bool RecordReader::next(std::string_view& record) noexcept {
    if (pos_ >= end_) {
        return false;
    }
    if (quote_ == nullptr || quote_ < pos_) {
        quote_ = find(pos_, end_, '"');
    }
    const char* const begin = pos_;
    const char* nl = simd::find_newline(pos_, end_);
    if (quote_ < nl) {
        pos_ = record_end(begin, end_, delimiter_, true);
    } else {
        pos_ = nl < end_ ? nl + 1 : end_;
    }
    record = trim_line_end(begin, pos_);
    return true;
}

std::vector<std::string_view> split(std::string_view text, char delimiter, std::size_t parts) {
    std::vector<std::string_view> out;
    const char* const begin = text.data();
    const char* const end = begin + text.size();
    parts = std::max<std::size_t>(parts, 1);
    const char* piece = begin;
    const char* p = begin; // always at a record start
    const char* quote = find(begin, end, '"');
    for (std::size_t k = 1; k < parts && p < end; ++k) {
        const char* const target = begin + text.size() / parts * k;
        while (p < target) {
            if (quote < p) {
                quote = find(p, end, '"');
            }
            // Lines before the next quote end at their newline.
            if (quote >= target) {
                const char* nl = find(std::max(p, target - 1), end, '\n');
                if (nl < quote || quote == end) {
                    p = nl < end ? nl + 1 : end;
                    break;
                }
            }
            p = record_end(line_start(p, quote), end, delimiter, true);
        }
        if (p > piece) {
            out.emplace_back(piece, static_cast<std::size_t>(p - piece));
            piece = p;
        }
    }
    if (piece < end) {
        out.emplace_back(piece, static_cast<std::size_t>(end - piece));
    }
    return out;
}

std::size_t complete_length(std::string_view text, char delimiter) noexcept {
    const char* const begin = text.data();
    const char* const end = begin + text.size();
    const char* p = begin;
    while (true) {
        const char* const quote = find(p, end, '"');
        if (quote == end) {
            return static_cast<std::size_t>(line_start(p, end) - begin);
        }
        const char* const start = line_start(p, quote);
        const char* const stop = record_end(start, end, delimiter, false);
        if (stop == nullptr) {
            return static_cast<std::size_t>(start - begin);
        }
        p = stop;
    }
}

Extractor::Extractor(const std::vector<int>& wanted, std::size_t columns, char delimiter)
    : target_(columns, -1), wanted_(wanted.size()), delimiter_(delimiter) {
    for (std::size_t i = 0; i < wanted.size(); ++i) {
        if (wanted[i] >= 0) {
            target_[static_cast<std::size_t>(wanted[i])] = static_cast<int>(i);
        }
    }
}

json::LineStatus Extractor::extract(std::string_view record, std::vector<RawField>& out) const {
    if (record.empty()) {
        return json::LineStatus::Empty;
    }
    std::fill_n(out.begin(), wanted_, RawField{});
    std::size_t column = 0;
    const bool ok = each_field(record, delimiter_, [&](const RawField& field) {
        if (column == target_.size()) {
            return false; // more fields than the header
        }
        const int slot = target_[column++];
        if (slot >= 0) {
            out[static_cast<std::size_t>(slot)] = field;
        }
        return true;
    });
    return ok && column == target_.size() ? json::LineStatus::Ok : json::LineStatus::Malformed;
}

void unescape(std::string_view text, std::string& out) {
    for (std::size_t i = 0; i < text.size(); ++i) {
        out += text[i];
        if (text[i] == '"' && i + 1 < text.size() && text[i + 1] == '"') {
            ++i;
        }
    }
}

} // namespace vex::csv
