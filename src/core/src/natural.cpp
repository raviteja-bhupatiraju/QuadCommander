#include "qc/natural.hpp"

namespace qc {
namespace {
bool is_digit(char c) { return c >= '0' && c <= '9'; }
char fold(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }
}  // namespace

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
        const char ca = caseSensitive ? a[i] : fold(a[i]);
        const char cb = caseSensitive ? b[j] : fold(b[j]);
        if (ca != cb) {
            return static_cast<unsigned char>(ca) < static_cast<unsigned char>(cb) ? -1 : 1;
        }
        ++i;
        ++j;
    }
    if (i < a.size()) {
        return 1;
    }
    if (j < b.size()) {
        return -1;
    }
    return zerosTie;
}

}  // namespace qc
