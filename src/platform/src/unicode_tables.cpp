#include "unicode_tables.hpp"

#include <array>
#include <map>
#include <unordered_map>

namespace qc::detail {
namespace {

constexpr char32_t kGrave = 0x300, kAcute = 0x301, kCirc = 0x302, kTilde = 0x303, kMacron = 0x304, kBreve = 0x306,
                   kDot = 0x307, kDiaer = 0x308, kRing = 0x30A, kDAcute = 0x30B, kCaron = 0x30C,
                   kCedilla = 0x327, kOgonek = 0x328;

struct Letter {
    char32_t upper;  // precomposed capital
    char base;       // ASCII capital base letter
    char32_t mark;
    char32_t lower_step;  // lower-case code point = upper + lower_step
};

// Latin-1: lower = upper + 0x20. Latin Extended-A: lower = upper + 1.
constexpr std::array kLetters{
    Letter{0xC0, 'A', kGrave, 0x20},   Letter{0xC1, 'A', kAcute, 0x20},   Letter{0xC2, 'A', kCirc, 0x20},
    Letter{0xC3, 'A', kTilde, 0x20},   Letter{0xC4, 'A', kDiaer, 0x20},   Letter{0xC5, 'A', kRing, 0x20},
    Letter{0xC7, 'C', kCedilla, 0x20}, Letter{0xC8, 'E', kGrave, 0x20},   Letter{0xC9, 'E', kAcute, 0x20},
    Letter{0xCA, 'E', kCirc, 0x20},    Letter{0xCB, 'E', kDiaer, 0x20},   Letter{0xCC, 'I', kGrave, 0x20},
    Letter{0xCD, 'I', kAcute, 0x20},   Letter{0xCE, 'I', kCirc, 0x20},    Letter{0xCF, 'I', kDiaer, 0x20},
    Letter{0xD1, 'N', kTilde, 0x20},   Letter{0xD2, 'O', kGrave, 0x20},   Letter{0xD3, 'O', kAcute, 0x20},
    Letter{0xD4, 'O', kCirc, 0x20},    Letter{0xD5, 'O', kTilde, 0x20},   Letter{0xD6, 'O', kDiaer, 0x20},
    Letter{0xD9, 'U', kGrave, 0x20},   Letter{0xDA, 'U', kAcute, 0x20},   Letter{0xDB, 'U', kCirc, 0x20},
    Letter{0xDC, 'U', kDiaer, 0x20},   Letter{0xDD, 'Y', kAcute, 0x20},
    Letter{0x100, 'A', kMacron, 1},    Letter{0x102, 'A', kBreve, 1},     Letter{0x104, 'A', kOgonek, 1},
    Letter{0x106, 'C', kAcute, 1},     Letter{0x108, 'C', kCirc, 1},      Letter{0x10A, 'C', kDot, 1},
    Letter{0x10C, 'C', kCaron, 1},     Letter{0x10E, 'D', kCaron, 1},     Letter{0x112, 'E', kMacron, 1},
    Letter{0x114, 'E', kBreve, 1},     Letter{0x116, 'E', kDot, 1},       Letter{0x118, 'E', kOgonek, 1},
    Letter{0x11A, 'E', kCaron, 1},     Letter{0x11C, 'G', kCirc, 1},      Letter{0x11E, 'G', kBreve, 1},
    Letter{0x120, 'G', kDot, 1},       Letter{0x122, 'G', kCedilla, 1},   Letter{0x124, 'H', kCirc, 1},
    Letter{0x128, 'I', kTilde, 1},     Letter{0x12A, 'I', kMacron, 1},    Letter{0x12C, 'I', kBreve, 1},
    Letter{0x12E, 'I', kOgonek, 1},    Letter{0x134, 'J', kCirc, 1},      Letter{0x136, 'K', kCedilla, 1},
    Letter{0x139, 'L', kAcute, 1},     Letter{0x13B, 'L', kCedilla, 1},   Letter{0x13D, 'L', kCaron, 1},
    Letter{0x143, 'N', kAcute, 1},     Letter{0x145, 'N', kCedilla, 1},   Letter{0x147, 'N', kCaron, 1},
    Letter{0x14C, 'O', kMacron, 1},    Letter{0x14E, 'O', kBreve, 1},     Letter{0x150, 'O', kDAcute, 1},
    Letter{0x154, 'R', kAcute, 1},     Letter{0x156, 'R', kCedilla, 1},   Letter{0x158, 'R', kCaron, 1},
    Letter{0x15A, 'S', kAcute, 1},     Letter{0x15C, 'S', kCirc, 1},      Letter{0x15E, 'S', kCedilla, 1},
    Letter{0x160, 'S', kCaron, 1},     Letter{0x162, 'T', kCedilla, 1},   Letter{0x164, 'T', kCaron, 1},
    Letter{0x168, 'U', kTilde, 1},     Letter{0x16A, 'U', kMacron, 1},    Letter{0x16C, 'U', kBreve, 1},
    Letter{0x16E, 'U', kRing, 1},      Letter{0x170, 'U', kDAcute, 1},    Letter{0x172, 'U', kOgonek, 1},
    Letter{0x174, 'W', kCirc, 1},      Letter{0x176, 'Y', kCirc, 1},      Letter{0x179, 'Z', kAcute, 1},
    Letter{0x17B, 'Z', kDot, 1},       Letter{0x17D, 'Z', kCaron, 1},
    Letter{0x178, 'Y', kDiaer, 0},  // lower case is U+00FF, added below
};

struct Decomposition {
    char32_t base;
    char32_t mark;
};

struct Tables {
    std::unordered_map<char32_t, Decomposition> decompose;
    std::map<std::pair<char32_t, char32_t>, char32_t> compose;

    void add(char32_t composed, char32_t base, char32_t mark) {
        decompose.emplace(composed, Decomposition{base, mark});
        compose.emplace(std::pair{base, mark}, composed);
    }
    Tables() {
        for (const auto& l : kLetters) {
            add(l.upper, static_cast<char32_t>(l.base), l.mark);
            if (l.lower_step != 0)
                add(l.upper + l.lower_step, static_cast<char32_t>(l.base) + 0x20, l.mark);
        }
        add(0xFF, U'y', kDiaer);
    }
};

const Tables& tables() {
    static const Tables t;
    return t;
}

}  // namespace

std::u32string nfd(std::u32string_view s) {
    std::u32string out;
    out.reserve(s.size());
    for (const char32_t cp : s) {
        if (const auto it = tables().decompose.find(cp); it != tables().decompose.end()) {
            out.push_back(it->second.base);
            out.push_back(it->second.mark);
        } else {
            out.push_back(cp);
        }
    }
    return out;
}

std::u32string nfc(std::u32string_view s) {
    std::u32string out;
    out.reserve(s.size());
    for (const char32_t cp : s) {
        if (!out.empty()) {
            if (const auto it = tables().compose.find({out.back(), cp}); it != tables().compose.end()) {
                out.back() = it->second;
                continue;
            }
        }
        out.push_back(cp);
    }
    return out;
}

namespace {
constexpr bool in(char32_t c, char32_t lo, char32_t hi) { return c >= lo && c <= hi; }

char32_t fold(char32_t c) {
    if (in(c, U'A', U'Z')) return c + 0x20;
    if (c < 0x80) return c;
    if (in(c, 0xC0, 0xDE) && c != 0xD7) return c + 0x20;
    if (in(c, 0x100, 0x12F) || in(c, 0x132, 0x137) || in(c, 0x14A, 0x177)) return (c % 2 == 0) ? c + 1 : c;
    if (in(c, 0x139, 0x148) || in(c, 0x179, 0x17E)) return (c % 2 == 1) ? c + 1 : c;
    if (c == 0x178) return 0xFF;
    if (in(c, 0x391, 0x3A9) && c != 0x3A2) return c + 0x20;
    if (in(c, 0x410, 0x42F)) return c + 0x20;
    if (in(c, 0x400, 0x40F)) return c + 0x50;
    return c;
}
}  // namespace

std::u32string fold_case(std::u32string_view s) {
    std::u32string out(s);
    for (auto& c : out) c = fold(c);
    return out;
}

}  // namespace qc::detail
