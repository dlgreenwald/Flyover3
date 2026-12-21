// layout.cpp — port of matrix/layout.py: pure geometry + type-label math.
// The nickname check goes through the generated table (nicknames.h)
// instead of the CP per-file read; everything else mirrors the Python.
#include "layout.h"

#include <cstdio>
#include <cstring>

#include "nicknames.h"

namespace m2 {

// ---- ASCII char classes (Python str method equivalents) -------------------
static bool isdig(char c) { return c >= '0' && c <= '9'; }
static bool isalp(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
static bool isaln(char c) { return isalp(c) || isdig(c); }
static bool isvowel(char c) {
    return c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u' ||
           c == 'A' || c == 'E' || c == 'I' || c == 'O' || c == 'U';
}
static bool iswsp(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}
static bool has_digit(const std::string& s) {
    for (char c : s)
        if (isdig(c)) return true;
    return false;
}
static bool all_digits(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s)
        if (!isdig(c)) return false;
    return true;
}
static bool all_alpha(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s)
        if (!isalp(c)) return false;
    return true;
}

// Python str.split() with no separator: runs of whitespace.
static std::vector<std::string> split_ws(const std::string& s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && iswsp(s[i])) ++i;
        size_t b = i;
        while (i < s.size() && !iswsp(s[i])) ++i;
        if (i > b) out.push_back(s.substr(b, i - b));
    }
    return out;
}

// Python w.strip(",") — all leading/trailing commas.
static std::string strip_commas(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && s[b] == ',') ++b;
    while (e > b && s[e - 1] == ',') --e;
    return s.substr(b, e - b);
}

// Python wl.capitalize(): first char upper, rest lower.
static std::string capitalize(const std::string& s) {
    if (s.empty()) return s;
    std::string r = lower(s);
    if (r[0] >= 'a' && r[0] <= 'z') r[0] -= 32;
    return r;
}

// ---- geometry --------------------------------------------------------------
double haversine_nm(double a_lat, double a_lon, double b_lat, double b_lon) {
    double p1 = a_lat * 3.14159265358979323846 / 180.0;
    double p2 = b_lat * 3.14159265358979323846 / 180.0;
    double dp = p2 - p1;
    double dl = (b_lon - a_lon) * 3.14159265358979323846 / 180.0;
    double sd = std::sin(dp / 2), sl = std::sin(dl / 2);
    double h = sd * sd + std::cos(p1) * std::cos(p2) * sl * sl;
    double s = std::sqrt(h);
    if (s > 1.0) s = 1.0;  // Python min(1.0, ...)
    return 2 * kREarthNm * std::asin(s);
}

RoutePct pct_of_route(double pos_lat, double pos_lon, const Airport* origin,
                      const Airport* dest, double tolerance) {
    RoutePct out{NaN, false};
    if (!origin || !dest) return out;
    if (!isnum(pos_lat) || !isnum(pos_lon) || !isnum(origin->lat) ||
        !isnum(origin->lon) || !isnum(dest->lat) || !isnum(dest->lon))
        return out;
    double d_od = haversine_nm(origin->lat, origin->lon, dest->lat, dest->lon);
    double d_flown = haversine_nm(origin->lat, origin->lon, pos_lat, pos_lon);
    double d_rem = haversine_nm(pos_lat, pos_lon, dest->lat, dest->lon);
    bool gate = d_od > 0 && d_flown + d_rem <= tolerance * d_od;
    if (!gate) return out;
    double pct = 100.0 * d_flown / (d_flown + d_rem);
    if (pct < 0.0) pct = 0.0;
    if (pct > 100.0) pct = 100.0;
    out.pct = pct;
    out.confirmed = true;
    return out;
}

double seconds_to_ground(double alt, double rate) {
    if (!isnum(alt) || !isnum(rate) || rate >= -50.0) return NaN;
    return alt / std::fabs(rate) * 60.0;
}

bool landing_imminent(double alt, double gs, double rate, double alt_ft,
                      double window_s) {
    if (!isnum(alt)) return false;
    double g = isnum(gs) ? gs : 0.0;  // Python (gs or 0)
    if (alt < 100.0 && g < 60.0) return true;  // effectively on the ground
    if (alt > alt_ft) return false;
    double t = seconds_to_ground(alt, rate);
    return isnum(t) && t <= window_s;
}

// line 2 arc (matrix/layout.py ARC): x linear in pct, y a parabola peaking
// at the apex over the middle of the span.
Pt arc_point(double pct, const ArcGeom& a) {
    double p = isnum(pct) ? pct : 50.0;  // Python None -> 50.0
    double t = p / 100.0;
    if (t < 0.0) t = 0.0;
    if (t > 1.0) t = 1.0;
    Pt out;
    out.x = a.x0 + (a.x1 - a.x0) * t;
    out.y = a.base_y - 4.0 * a.apex * t * (1.0 - t);
    return out;
}

int range_label_x(double range_val) {
    double rv = isnum(range_val) && range_val != 0.0 ? range_val : 0.0;
    char label[32];
    snprintf(label, sizeof(label), "%.0f", rv);
    return kWidth - kCharW * (int)std::strlen(label);
}

// The rising home->range line (matrix/layout.py range_line): home icon's
// top-right corner up to one char left of the right-aligned range label.
Pt range_line_point(double frac, double range_val) {
    int x1 = range_label_x(range_val) - 1;
    double f = isnum(frac) ? frac : 0.0;  // Python None -> 0.0
    if (f < 0.0) f = 0.0;
    if (f > 1.0) f = 1.0;
    Pt out;
    out.x = 11 + (x1 - 11) * f;   // RANGE_LINE_START x0=11
    out.y = 29 + (kLine2Y - 29) * f;  // y0=29 -> y1=LINE2_Y
    return out;
}

Rect plane_rect(double cx, double cy, int size, int top_limit,
                int bottom_limit) {
    Rect out;
    int left = (int)(cx - size / 2.0);
    int top = (int)(cy - size / 2.0);
    if (top < top_limit) top = top_limit;
    int hi = bottom_limit - size;
    if (top > hi) top = hi;
    if (left < 0) left = 0;
    int lw = kWidth - size;
    if (left > lw) left = lw;
    out.left = left;
    out.top = top;
    return out;
}

// ---- type-label math -------------------------------------------------------
// MAKER_ABBREV (matrix/layout.py), verbatim; >8-char makers only.
struct MakerAbbrev {
    const char* key;
    const char* val;
};
static const MakerAbbrev kMakerAbbrev[] = {
    {"Bombardier", "BBD"},
    {"Raytheon Aircraft Company", "Raytheon"},
    {"Costruzioni Aeronautiche Tecna", "Tecna"},
    {"Costruzioni Aeronautiche", "Tecnam"},
    {"Czech Sport Aircraft", "Czech SA"},
    {"Aerospatiale", "Aerosp'"},
    {"Grumman American Avn. Co", "Grumman"},
    {"Israel Aircraft Industri", "IAI"},
    {"Israel Aircraft Industries", "IAI"},
    {"Diamond Aircraft Industries", "Diamond"},
    {"Diamond Aircraft Twin St", "Diamond"},
    {"Diamond Aircraft Ind Gmb", "Diamond"},
    {"Airbus Helicopters", "Airbus"},
    {"American Champion", "Champion"},
    {"Beechcraft Corp", "Beech"},
    {"Beechcraft", "Beech"},
    {"Cirrus Design", "Cirrus"},
    {"Cirrus Design Corperation", "Cirrus"},
    {"Eclipse Aviation", "Eclipse"},
    {"Robinson Helicopter", "Robinson"},
    {"Mike Mcgee", "Sling"},
    {"AgustaWestland", "Agusta"},
    {"McDonnell Douglas", "McDonnel"},
    {"McDonnell", "McDonnel"},
    {"Boeing-McDonnell Douglas", "Boeing"},
    {"Bell Boeing", "Bell"},
    {"Hawker Beechcraft Corp", "Beech"},
    {"Hawker Beechcraft", "Beech"},
    {"Evektor-Aerotechnik", "Evektor"},
    {"Honda Aircraft Company", "Honda"},
    {"Vulcanair S P A", "Vulcanair"},
    {"Pipistrel D O O", "Pipistrel"},
    {"American Legend Aircraft", "American Legend"},
    {"Raytheon Aircraft Compan", "Raytheon"},
};
// makers whose digits-only model needs its NAME ("Phenom 300", not 300)
static const char* const kPreferName[] = {"Embraer"};
// types whose popular name outranks the code ("the iconic name")
static const char* const kIconicCode = "V-22";
static const char* const kIconicName = "Osprey";

// GA MARKETED MODEL NAMES: multi-word phrases first; the scroller keeps
// the full designation.
struct ModelPhrase {
    const char* phrase;
    const char* title;
};
static const ModelPhrase kModelPhrases[] = {
    {"long ranger", "Long Ranger"},
    {"golden eagle", "Golden Eagle"},
    {"king air", "King Air"},
    {"super cub", "Super Cub"},
    {"dreamliner", "Dreamlinr"},   // the 787 (the user's spelling)
    {"globalranger", "429"},       // the B429: beats the generic "ranger"
    {"jet ranger", "505"},         // the B505: ditto
};
static const char* const kModelNames[] = {
    "bonanza", "baron", "duke", "duchess", "mentor", "skyhawk",
    "skylark", "skylane", "stationair", "centurion", "cardinal",
    "crusader", "chancellor", "conquest", "cherokee", "warrior",
    "archer", "arrow", "aztec", "seneca", "seminole", "comanche",
    "colt", "cheyenne", "navajo", "saratoga", "cub", "husky",
    "aerostar", "commander", "yankee", "caravan", "skymaster",
};
// the curated spellings for the model names (the user's abbreviations)
static const char* kNameFormKey = "commander";
static const char* kNameFormVal = "Commandr";

static const char* const kNoiseWords[] = {
    "max", "ng", "skyhawk", "warrior", "cherokee", "centurion",
    "conquest", "commander", "baron", "black", "hawk", "fury", "twin",
    "comanche", "corp", "inc", "avn.", "co", "company", "industries",
    "industrial", "industri", "design", "helicopters", "aviation",
    "aircraft", "turbo", "american", "ranger", "global", "long", "iv",
    "doo", "ajdovscina", "with", "and", "the", "for", "very",
};

static bool in_str_list(const char* const* list, size_t n,
                        const std::string& s) {
    for (size_t i = 0; i < n; ++i)
        if (s == list[i]) return true;
    return false;
}

static std::string strip_series(const std::string& token) {
    // 737NG -> 737, 737MAX8 -> 737, PA-46-701TP -> PA-46, EMB-175 -> E175.
    std::string u = upper(token);
    static const char* const sufs[] = {"MAX8", "MAX9", "MAX10", "MAX", "NG"};
    for (const char* suf : sufs) {
        size_t sl = std::strlen(suf);
        if (u.size() >= sl && u.compare(u.size() - sl, sl, suf) == 0) {
            std::string base = token.substr(0, token.size() - sl);
            if (!base.empty() && isdig(base.back())) return base;
        }
    }
    size_t i = token.rfind('-');
    if (i != std::string::npos && i > 0) {
        std::string tail = token.substr(i + 1);
        // Python precedence: (tail and tail[0].isdigit()) or (the ET rule)
        if ((!tail.empty() && isdig(tail[0])) ||
            (tail.size() >= 2 && (tail[0] == 'E' || tail[0] == 'T') &&
             has_digit(tail))) {
            std::string head = token.substr(0, i);
            if (!head.empty() && has_digit(head)) return head;
        }
    }
    if (u.compare(0, 4, "EMB-") == 0 && token.size() > 4 && isdig(token[4]))
        return "E" + token.substr(4);
    return token;
}

static std::string fit(const std::string& word, int width) {
    // The word at display width: fits, or drops one vowel to fit (the
    // last vowel goes), else truncates -- never splits. The vowel-drop
    // only for pure words -- never designations.
    if ((int)word.size() <= width) return word;
    if ((int)word.size() == width + 1 && all_alpha(word)) {
        for (int i = (int)word.size() - 1; i > 0; --i)
            if (isvowel(word[i]))
                return word.substr(0, i) + word.substr(i + 1);
    }
    return word.substr(0, width);
}

std::string normalize_type(const std::string& label_in, int width,
                           const std::string& code) {
    std::string label = strip(label_in);
    if (label.empty()) return "";
    // the AIRBUS airliners: "A380-841"/"A-380-800" -> "Airbus A-380" (the
    // family form, the digit variant dropped; letter suffixes survive).
    if (!label.empty() && label[0] == 'A') {
        std::string rest = (label.size() >= 2 && label[1] == '-')
                               ? label.substr(2)
                               : label.substr(1);
        if (rest.size() >= 3 && isdig(rest[0]) && isdig(rest[1]) &&
            isdig(rest[2])) {
            size_t j = 3;
            while (j < rest.size() && isaln(rest[j])) ++j;
            return "Airbus A-" + rest.substr(0, j);
        }
    }
    // the curated common name outranks everything, at any width (checked
    // against the generated table instead of the CP file read)
    if (!code.empty()) {
        std::string nick = nickname_lookup(code);
        if (!nick.empty()) {
            bool ok = true;
            for (const std::string& w : split_ws(nick))
                if ((int)w.size() > width) ok = false;
            if (ok) return nick;
        }
    }
    // maker: the longest MAKER_ABBREV key that prefixes the label, else
    // the first space-separated token.
    std::string maker, rest;
    const MakerAbbrev* matched = nullptr;
    for (const MakerAbbrev& e : kMakerAbbrev) {
        size_t klen = std::strlen(e.key);
        if (label == e.key ||
            (label.size() > klen && label.compare(0, klen, e.key) == 0 &&
             label[klen] == ' ')) {
            if (!matched || klen > std::strlen(matched->key)) matched = &e;
        }
    }
    if (matched) {
        maker = matched->val;
        rest = strip(label.substr(std::strlen(matched->key)));
    } else {
        size_t sp = label.find(' ');
        if (sp == std::string::npos) {
            maker = label;
            rest = "";
        } else {
            maker = label.substr(0, sp);
            rest = label.substr(sp + 1);
        }
    }
    if (maker == "BELL") maker = "Bell";  // the hexdb shouts it
    // the iconic name outranks everything (substring match, as in Python)
    {
        const char* ic_code = kIconicCode;
        const char* ic_name = kIconicName;
        if (label.find(ic_code) != std::string::npos ||
            label.find(ic_name) != std::string::npos) {
            if ((int)std::strlen(ic_name) <= width) {
                std::string r = std::string(ic_code) + " " + ic_name;
                return strip(r);
            }
        }
    }
    // the MARKETED MODEL NAME beats the designation at the small widths;
    // the scroller (24) keeps the full designation with the variant
    if (width <= 16) {
        std::string name;
        bool have = false;
        std::string ll = lower(label);
        for (const ModelPhrase& ph : kModelPhrases) {
            if (ll.find(ph.phrase) != std::string::npos) {
                name = ph.title;
                have = true;
                break;
            }
        }
        if (!have) {
            for (const std::string& w : split_ws(rest)) {
                std::string wl = lower(strip_commas(w));
                if (in_str_list(kModelNames,
                                sizeof(kModelNames) / sizeof(*kModelNames),
                                wl)) {
                    // the curated spellings, else the capitalized name
                    name = (wl == kNameFormKey) ? kNameFormVal
                                                : capitalize(wl);
                    have = true;
                    break;
                }
            }
        }
        if (have) {
            std::string full = maker + " " + name;
            bool ok = true;
            for (const std::string& w : split_ws(full))
                if ((int)w.size() > width) ok = false;
            if (ok) return strip(full);
        }
    }
    // POSITIONAL rule: the FIRST digit-containing token is the model
    // (variants stripped); everything after it is noise -- dropped.
    // Tokens before it: noise words dropped, real names kept for PREFER.
    std::vector<std::string> kept;
    bool seen_digit = false;
    for (const std::string& w : split_ws(rest)) {
        std::string wl = lower(strip_commas(w));
        if (seen_digit) continue;
        if (in_str_list(kNoiseWords,
                        sizeof(kNoiseWords) / sizeof(*kNoiseWords), wl))
            continue;
        if (has_digit(w)) {
            seen_digit = true;
            kept.push_back(strip_series(w));
            continue;
        }
        kept.push_back(w);
    }
    std::string model;
    std::string digit_tok;
    for (const std::string& t : kept)
        if (has_digit(t)) {
            digit_tok = t;
            break;
        }
    if (!digit_tok.empty()) {
        bool digits_only = all_digits(digit_tok) && digit_tok.size() <= 3;
        bool prefer = false;
        for (const char* p : kPreferName)
            if (maker.compare(0, std::strlen(p), p) == 0) prefer = true;
        if (digits_only && prefer) {
            std::string best;
            for (const std::string& w : kept)
                if (!has_digit(w) && w.size() >= 4 && w.size() > best.size())
                    best = w;
            if (!best.empty()) model = best.substr(0, width);
        }
        if (model.empty()) model = digit_tok;
    }
    if (model.empty()) {
        std::string best;
        for (const std::string& w : kept)
            if (w.size() >= 4 && w.size() > best.size()) best = w;
        model = best;
    }
    if (model.empty()) {
        // maker-only labels (the hexdb source truncated before any model
        // token): the ABBREVIATED maker is the whole form
        return maker.substr(0, width);
    }
    model = fit(model, width);  // the drop-e/truncate rescue
    if ((int)maker.size() > width) return model;  // the model carries more
    return strip(maker + " " + model);
}

std::vector<std::string> type_pages(const std::string& label, int width) {
    auto pad = [&](const std::string& s) {
        std::string r = s;
        if ((int)r.size() < width) r.append((size_t)(width - r.size()), ' ');
        return r;
    };
    std::vector<std::string> out;
    std::string cur;
    for (const std::string& w : split_ws(label)) {
        if ((int)w.size() > width) {
            // one frame, never split across frames
            if (!cur.empty()) {
                out.push_back(pad(cur));
                cur.clear();
            }
            out.push_back(pad(fit(w, width)));
            continue;
        }
        std::string cand = strip(cur + " " + w);
        if ((int)cand.size() <= width) {
            cur = cand;
        } else {
            out.push_back(pad(cur));
            cur = w;
        }
    }
    if (!cur.empty()) out.push_back(pad(cur));
    if (out.empty()) out.push_back(pad(""));
    return out;
}

std::string marquee(const std::string& text, int index, int width) {
    if ((int)text.size() <= width) {
        std::string r = text;
        if ((int)r.size() < width) r.append((size_t)(width - r.size()), ' ');
        return r;
    }
    std::string base = text + "  ";
    size_t n = base.size();
    size_t i = (size_t)(((index % (int)n) + (int)n) % (int)n);
    std::string wrapped = base + base;
    return wrapped.substr(i, (size_t)width);
}

}  // namespace m2
