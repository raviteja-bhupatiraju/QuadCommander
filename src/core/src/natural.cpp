#include "qc/natural.hpp"

namespace qc {
namespace {
bool is_digit(char c) { return c >= '0' && c <= '9'; }

constexpr char32_t kInvalidBase = 0x110000;  // a byte that is not valid UTF-8 maps above Unicode, unfolded

// Decodes the code point at s[i] and advances i past it.
char32_t next_code_point(std::string_view s, std::size_t& i) {
    const auto b0 = static_cast<unsigned char>(s[i]);
    const int extra = b0 < 0x80 ? 0 : (b0 >> 5) == 0x6 ? 1 : (b0 >> 4) == 0xE ? 2 : (b0 >> 3) == 0x1E ? 3 : -1;
    if (extra < 0 || i + extra >= s.size()) {
        ++i;
        return b0 < 0x80 ? b0 : kInvalidBase + b0;
    }
    char32_t cp = extra == 0 ? b0 : b0 & (0x3F >> extra);
    for (int k = 1; k <= extra; ++k) {
        const auto b = static_cast<unsigned char>(s[i + k]);
        if ((b & 0xC0) != 0x80) {
            ++i;
            return kInvalidBase + b0;
        }
        cp = (cp << 6) | (b & 0x3F);
    }
    i += extra + 1;
    return cp;
}

bool in(char32_t c, char32_t lo, char32_t hi) { return c >= lo && c <= hi; }
}  // namespace

char32_t fold_case(char32_t c) {
    if (c < 0x80) {
        return in(c, 'A', 'Z') ? c + 32 : c;
    }
    if (in(c, 0xC0, 0xDE)) {  // Latin-1
        return c == 0xD7 ? c : c + 32;
    }
    if (c == 0x178) { return 0xFF; }
    const bool evenPairs = (in(c, 0x100, 0x137) && c != 0x130) || in(c, 0x14A, 0x177);  // Latin Extended-A
    const bool oddPairs = in(c, 0x139, 0x148) || in(c, 0x179, 0x17E);
    if ((evenPairs && (c & 1) == 0) || (oddPairs && (c & 1) == 1)) { return c + 1; }
    if (in(c, 0x391, 0x3AB) && c != 0x3A2) { return c + 32; }  // Greek
    if (c == 0x3C2) { return 0x3C3; }                         // final sigma
    if (c == 0x386) { return 0x3AC; }
    if (in(c, 0x388, 0x38A)) { return c + 37; }
    if (c == 0x38C) { return 0x3CC; }
    if (c == 0x38E || c == 0x38F) { return c + 63; }
    if (in(c, 0x410, 0x42F)) { return c + 32; }  // Cyrillic
    if (in(c, 0x400, 0x40F)) { return c + 80; }
    if ((in(c, 0x460, 0x481) || in(c, 0x48A, 0x4BF) || in(c, 0x4D0, 0x52F)) && (c & 1) == 0) { return c + 1; }
    return c;
}

bool equal_folded(std::string_view a, std::string_view b) {
    std::size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (fold_case(next_code_point(a, i)) != fold_case(next_code_point(b, j))) {
            return false;
        }
    }
    return i == a.size() && j == b.size();
}

int natural_compare(std::string_view a, std::string_view b, bool caseSensitive) {
    std::size_t i = 0, j = 0;
    int zerosTie = 0;  // fewer leading zeros sorts first, but only as a final tie-break
    while (i < a.size() && j < b.size()) {
        if (is_digit(a[i]) && is_digit(b[j])) {
            const auto ai = i, bj = j;
            while (i < a.size() && a[i] == '0') {
                ++i;
            }
            while (j < b.size() && b[j] == '0') {
                ++j;
            }
            const auto zerosA = i - ai, zerosB = j - bj;
            const auto ds = i, dt = j;
            while (i < a.size() && is_digit(a[i])) {
                ++i;
            }
            while (j < b.size() && is_digit(b[j])) {
                ++j;
            }
            const auto lenA = i - ds, lenB = j - dt;
            if (lenA != lenB) {
                return lenA < lenB ? -1 : 1;
            }
            if (const int c = a.compare(ds, lenA, b.substr(dt, lenB)); c != 0) {
                return c < 0 ? -1 : 1;
            }
            if (zerosTie == 0 && zerosA != zerosB) {
                zerosTie = zerosA < zerosB ? -1 : 1;
            }
            continue;
        }
        const auto ca = next_code_point(a, i);
        const auto cb = next_code_point(b, j);
        const auto fa = caseSensitive ? ca : fold_case(ca);
        const auto fb = caseSensitive ? cb : fold_case(cb);
        if (fa != fb) {
            return fa < fb ? -1 : 1;
        }
    }
    if (i < a.size()) {
        return 1;
    }
    if (j < b.size()) {
        return -1;
    }
    if (zerosTie != 0) {
        return zerosTie;
    }
    // Names that differ only by case must still have one stable order (e.g. "B" before "b").
    const int raw = a.compare(b);
    return raw < 0 ? -1 : (raw > 0 ? 1 : 0);
}

}  // namespace qc
