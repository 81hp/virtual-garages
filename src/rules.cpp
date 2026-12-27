#include "rules.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <cstring>

namespace vg {

namespace {

uint32_t u32_at(const uint8_t* p)
{
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}
float f32_at(const uint8_t* p)
{
    float v;
    std::memcpy(&v, p, 4);
    return v;
}
void put_f32(uint8_t* p, float v) { std::memcpy(p, &v, 4); }

std::string trim(std::string_view s)
{
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a])))
        ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1])))
        --b;
    return std::string(s.substr(a, b - a));
}
std::string lower(std::string s)
{
    for (auto& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
std::optional<int64_t> to_int(const std::string& s)
{
    std::string digits;
    for (char c : s)
        if (c != ',' && c != '_' && c != '$')
            digits += c;
    int64_t v = 0;
    const auto r = std::from_chars(digits.data(), digits.data() + digits.size(), v);
    if (r.ec != std::errc() || r.ptr != digits.data() + digits.size() || digits.empty())
        return std::nullopt;
    return v;
}
std::optional<bool> to_bool(const std::string& s)
{
    const auto v = lower(s);
    if (v == "true" || v == "1" || v == "yes" || v == "on")
        return true;
    if (v == "false" || v == "0" || v == "no" || v == "off")
        return false;
    return std::nullopt;
}

} // namespace

Config default_config()
{
    Config c;
    c.garages = {{{"Little Havana Lock-Up", 2, 75000},
                  {"Washington Beach Lock-Up", 2, 75000},
                  {"Port Gellhorn Storage Unit", 3, 160000},
                  {"Ambrosia Storage Unit", 3, 160000},
                  {"Vice Port Warehouse", 5, 450000},
                  {"Grassrivers Warehouse", 5, 450000}}};
    return c;
}

Config parse_ini(std::string_view text)
{
    Config c = default_config();
    std::string section;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string_view::npos)
            end = text.size();
        std::string_view line = text.substr(pos, end - pos);
        pos = end + 1;
        // A comment starts with ; or # (names may not hold them).
        if (const size_t cut = line.find_first_of(";#"); cut != std::string_view::npos)
            line = line.substr(0, cut);
        const std::string t = trim(line);
        if (t.empty())
            continue;
        if (t.front() == '[' && t.back() == ']') {
            section = lower(trim(std::string_view(t).substr(1, t.size() - 2)));
            continue;
        }
        const size_t eq = t.find('=');
        if (eq == std::string::npos)
            continue;
        const std::string key = lower(trim(std::string_view(t).substr(0, eq)));
        const std::string value = trim(std::string_view(t).substr(eq + 1));
        if (section == "virtual_garages") {
            if (key == "enabled")
                c.enabled = to_bool(value).value_or(c.enabled);
            else if (key == "shop")
                c.shop = to_bool(value).value_or(c.shop);
            continue;
        }
        // [garage1] .. [garage6]
        if (section.size() == 7 && section.rfind("garage", 0) == 0 && section[6] >= '1' && section[6] <= '6') {
            auto& g = c.garages[section[6] - '1'];
            if (key == "name" && !value.empty())
                g.name = value.substr(0, 40);
            else if (key == "spots") {
                if (const auto v = to_int(value))
                    g.spots = static_cast<int>(std::clamp<int64_t>(*v, 1, kMaxSpots));
            } else if (key == "price") {
                if (const auto v = to_int(value))
                    g.price = std::clamp<int64_t>(*v, 0, 999'999'999);
            }
        }
        if (pos > text.size())
            break;
    }
    return c;
}

int layout_slots(const Config& c)
{
    int most = kMinLayoutSlots;
    for (const auto& g : c.garages)
        most = std::max(most, g.spots);
    return std::min(most, kMaxSpots);
}

uint32_t joaat(std::string_view s)
{
    uint32_t h = 0;
    for (const char ch : s) {
        h += static_cast<uint8_t>(ch);
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    return h + (h << 15);
}

uint32_t spot_name(int i)
{
    char name[32];
    std::snprintf(name, sizeof(name), "slotid_vehicle_%d", i);
    return joaat(name);
}

int spot_number(uint32_t name, int up_to)
{
    for (int i = 0; i < up_to; ++i)
        if (spot_name(i) == name)
            return i;
    return -1;
}

Place find(const uint8_t* rows, int n, uint32_t stride, uint32_t src, uint32_t dst)
{
    Place p;
    p.at = n;
    uint32_t before = 0;
    for (int i = 0; i < n; ++i) {
        const uint32_t k = u32_at(rows + size_t(i) * stride);
        if (i && k <= before)
            p.sorted = false;
        before = k;
        if (k == dst)
            p.present = true;
        if (k == src)
            p.src = i;
        if (k > dst && p.at == n)
            p.at = i;
    }
    return p;
}

void insert(uint8_t* rows, int n, uint32_t stride, int at, const uint8_t* row)
{
    uint8_t* p = rows + size_t(at) * stride;
    std::memmove(p + stride, p, size_t(n - at) * stride);
    std::memcpy(p, row, stride);
}

int swap_keys(uint8_t* p, size_t bytes, const Swap* swaps, int count)
{
    int n = 0;
    for (size_t o = 0; o + 4 <= bytes; o += 4)
        for (int i = 0; i < count; ++i)
            if (u32_at(p + o) == swaps[i].from) {
                std::memcpy(p + o, &swaps[i].to, 4);
                ++n;
                break;
            }
    return n;
}

// Far south-west of every garage the game has (they span about x -6840..1958,
// y -5706..4214), 100 m apart, so the game always prefers a free real spot
// nearer the player. Nothing is ever parked here: the place's area event is
// never passed on (see the plugin), so the game never puts the cars out.
Vec virtual_lot(int garage) { return {-12000.0f - 100.0f * static_cast<float>(garage), -12000.0f, 1.0f}; }

int build_points(const uint8_t* tmpl, int n, int garage, int spots, uint8_t* out)
{
    const uint8_t* first = nullptr;
    for (int i = 0; i < n; ++i)
        if (u32_at(tmpl + size_t(i) * kPointSize) == spot_name(0))
            first = tmpl + size_t(i) * kPointSize;
    if (!first || spots < 1 || spots > kMaxSpots)
        return 0;
    const Vec lot = virtual_lot(garage);
    const float fx = f32_at(first + 0x10), fy = f32_at(first + 0x14), fz = f32_at(first + 0x18);
    auto place = [](uint8_t* p, float x, float y, float z) {
        put_f32(p + 0x10, x);
        put_f32(p + 0x14, y);
        put_f32(p + 0x18, z);
        put_f32(p + 0x1C, x); // the game keeps x again here
    };
    int m = 0;
    for (int s = 0; s < spots; ++s) {
        uint8_t* p = out + size_t(m++) * kPointSize;
        std::memcpy(p, first, kPointSize);
        const uint32_t name = spot_name(s);
        std::memcpy(p, &name, 4);
        place(p, lot.x + 8.0f * static_cast<float>(s), lot.y, lot.z);
    }
    for (int i = 0; i < n; ++i) {
        const uint8_t* o = tmpl + size_t(i) * kPointSize;
        if (spot_number(u32_at(o)) >= 0)
            continue; // the template's own spots are replaced by ours
        uint8_t* p = out + size_t(m++) * kPointSize;
        std::memcpy(p, o, kPointSize);
        const float x = f32_at(o + 0x10), y = f32_at(o + 0x14), z = f32_at(o + 0x18);
        if (x != 0.0f || y != 0.0f)
            place(p, x - fx + lot.x, y - fy + lot.y, z - fz + lot.z);
    }
    return m;
}

int make_slots(int count, Slot* out)
{
    for (int i = 0; i < count; ++i)
        out[i] = {spot_name(i), 1, 0xFFFFFFFFu};
    std::sort(out, out + count, [](const Slot& a, const Slot& b) { return a.name < b.name; });
    return count;
}

int make_price_slots(const PriceSlot* have, int n, uint32_t item, int count, PriceSlot* out)
{
    int m = 0;
    for (int i = 0; i < n; ++i)
        out[m++] = have[i];
    for (int s = 0; s < count; ++s) {
        const uint32_t name = spot_name(s);
        bool there = false;
        for (int i = 0; i < n; ++i)
            there |= have[i].name == name;
        if (!there)
            out[m++] = {name ^ item, name, 0, 1, {}};
    }
    std::sort(out, out + m, [](const PriceSlot& a, const PriceSlot& b) { return a.hash < b.hash; });
    return m;
}

namespace {

// Finds "key": in a flat JSON object and returns the text after it.
std::optional<std::string_view> after_key(std::string_view json, std::string_view key)
{
    const std::string needle = "\"" + std::string(key) + "\"";
    size_t pos = 0;
    while ((pos = json.find(needle, pos)) != std::string_view::npos) {
        size_t p = pos + needle.size();
        while (p < json.size() && std::isspace(static_cast<unsigned char>(json[p])))
            ++p;
        if (p < json.size() && json[p] == ':') {
            ++p;
            while (p < json.size() && std::isspace(static_cast<unsigned char>(json[p])))
                ++p;
            return json.substr(p);
        }
        pos += needle.size();
    }
    return std::nullopt;
}
std::optional<int64_t> read_number(std::string_view s)
{
    size_t n = 0;
    while (n < s.size() && (std::isdigit(static_cast<unsigned char>(s[n])) || s[n] == '-' || s[n] == '.' || s[n] == 'e' ||
                            s[n] == 'E' || s[n] == '+'))
        ++n;
    if (!n)
        return std::nullopt;
    double d = 0;
    const auto r = std::from_chars(s.data(), s.data() + n, d);
    if (r.ec != std::errc() || d != d || d > 9e15 || d < -9e15)
        return std::nullopt;
    return static_cast<int64_t>(d);
}
std::optional<std::string> read_string(std::string_view s)
{
    if (s.empty() || s[0] != '"')
        return std::nullopt;
    std::string out;
    for (size_t i = 1; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '"')
            return out;
        if (c == '\\') {
            if (++i >= s.size())
                return std::nullopt;
            out += s[i] == 'n' ? '\n' : s[i]; // only plain names are expected here
            continue;
        }
        out += c;
    }
    return std::nullopt;
}

} // namespace

std::optional<Call> parse_call(std::string_view json)
{
    Call c;
    const auto id = after_key(json, "id");
    const auto app = after_key(json, "app");
    const auto fn = after_key(json, "fn");
    if (!id || !app || !fn)
        return std::nullopt;
    const auto idv = read_number(*id);
    auto appv = read_string(*app);
    auto fnv = read_string(*fn);
    if (!idv || !appv || !fnv)
        return std::nullopt;
    c.id = *idv;
    c.app = std::move(*appv);
    c.fn = std::move(*fnv);
    if (const auto args = after_key(json, "args"); args && !args->empty() && (*args)[0] == '[') {
        size_t p = 1;
        while (p < args->size() && std::isspace(static_cast<unsigned char>((*args)[p])))
            ++p;
        c.arg0 = read_number(args->substr(p));
    }
    return c;
}

std::string json_string(std::string_view s)
{
    std::string out = "\"";
    for (const char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (static_cast<unsigned char>(c) < 0x20) {
            out += ' ';
        } else {
            out += c;
        }
    }
    return out + "\"";
}

BuyBlock can_buy(int garage, bool ready, bool busy, bool owned, bool shop, int64_t bank, int64_t price, bool settled)
{
    if (garage < 0 || garage >= kGarages)
        return BuyBlock::unknown_garage;
    if (!shop)
        return BuyBlock::shop_closed;
    if (!ready)
        return BuyBlock::not_ready;
    if (busy)
        return BuyBlock::busy;
    // Before "owned": right after a load the inventory may not say yet what the player owns.
    if (!settled)
        return BuyBlock::just_loaded;
    if (owned)
        return BuyBlock::owned;
    if (bank < 0)
        return BuyBlock::no_bank;
    if (bank < price)
        return BuyBlock::too_poor;
    return BuyBlock::none;
}

const char* block_text(BuyBlock b)
{
    switch (b) {
    case BuyBlock::none: return "";
    case BuyBlock::unknown_garage: return "That garage doesn't exist.";
    case BuyBlock::not_ready: return "Still getting ready. Try again in a few seconds.";
    case BuyBlock::busy: return "Another purchase is going through. Wait a moment.";
    case BuyBlock::just_loaded: return "The game just loaded. Try again in a few seconds.";
    case BuyBlock::owned: return "You already own this one.";
    case BuyBlock::shop_closed: return "Sales are off in virtual-garages.ini.";
    case BuyBlock::no_bank: return "Your bank couldn't be read right now. Try again.";
    case BuyBlock::too_poor: return "Not enough money in the bank.";
    }
    return "";
}

bool Ledger::busy() const { return busy_garage() >= 0 || parked_; }
int Ledger::busy_garage() const
{
    for (int k = 0; k < kGarages; ++k)
        if (stage_[k] == Stage::waiting || stage_[k] == Stage::refund_due || stage_[k] == Stage::recharge_due)
            return k;
    return -1;
}
bool Ledger::open() const
{
    for (const Stage st : stage_)
        if (st != Stage::idle)
            return true;
    return false;
}
void Ledger::charged(int k, int64_t price, double now, double timeout, int64_t bank_after)
{
    stage_[k] = Stage::waiting; // also ends an old refund watch for k: this purchase pays for it
    amount_[k] = price;
    deadline_[k] = now + timeout;
    expected_ = bank_after;
}
Step Ledger::step(int k, bool owned, double now)
{
    if (parked_)
        return {};
    switch (stage_[k]) {
    case Stage::waiting:
        if (owned) {
            stage_[k] = Stage::idle;
            return {Step::done, 0};
        }
        if (now < deadline_[k])
            return {};
        stage_[k] = Stage::refund_due;
        return {Step::refund, amount_[k]};
    case Stage::refund_due:
        return {Step::refund, amount_[k]};
    case Stage::refunded:
        if (owned) {
            stage_[k] = Stage::recharge_due;
            return {Step::recharge, -amount_[k]};
        }
        if (now >= deadline_[k]) {
            stage_[k] = Stage::idle;
            return {Step::expired, 0};
        }
        return {};
    case Stage::recharge_due:
        return {Step::recharge, -amount_[k]};
    case Stage::idle:
        break;
    }
    return {};
}
void Ledger::moved(int k, bool ok, double now, int64_t bank_after)
{
    if (!ok)
        return; // asked again next time
    expected_ = bank_after;
    if (stage_[k] == Stage::refund_due) {
        stage_[k] = Stage::refunded;
        deadline_[k] = now + kLateWatch;
    } else if (stage_[k] == Stage::recharge_due) {
        stage_[k] = Stage::idle;
    }
}
void Ledger::park()
{
    if (open())
        parked_ = true;
}
bool Ledger::settle(int64_t bank)
{
    if (!parked_)
        return true;
    parked_ = false;
    if (bank >= 0 && bank == expected_)
        return true;
    forget_all();
    return false;
}
void Ledger::forget_all()
{
    stage_.fill(Stage::idle);
    amount_.fill(0);
    parked_ = false;
}

bool settled(double now, double last_load) { return now - last_load >= kAfterLoadSeconds; }

bool BadGate::bad(double now)
{
    if (count_++ == 0)
        first_ = now;
    return count_ >= times_ && now - first_ >= seconds_;
}

void HookRetry::attempted(double now, double seconds, bool busy)
{
    // Hooks that went in are progress, however long they took (the probe averaged ~77 ms a hook): the
    // rest a second later, so a slow but healthy session never counts toward giving up.
    if (!busy) {
        next_ = now + (seconds > kSlowTry ? 1.0 : 0.0);
        return;
    }
    if (now - window_ >= 60.0) {
        window_ = now;
        spent_ = 0;
    }
    spent_ += seconds;
    const bool slow = seconds > kSlowTry;
    slow_ += slow;
    static constexpr double kWaits[] = {2.0, 4.0, 8.0, 16.0, 30.0};
    double wait = kWaits[std::min(tries_++, 4)];
    if (slow)
        wait = std::max(wait, 30.0);
    next_ = now + wait;
    if (spent_ >= kTryBudget)
        next_ = std::max(next_, window_ + 60.0);
    if (slow_ >= kMaxSlow)
        gave_up_ = true;
}

Bought parse_bought(std::string_view text)
{
    Bought b{};
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string_view::npos)
            end = text.size();
        const std::string line = trim(text.substr(pos, end - pos));
        pos = end + 1;
        const size_t eq = line.find('=');
        if (eq == std::string::npos)
            continue;
        const std::string key = lower(trim(std::string_view(line).substr(0, eq)));
        const auto v = to_int(trim(std::string_view(line).substr(eq + 1)));
        if (key.size() == 7 && key.rfind("garage", 0) == 0 && key[6] >= '1' && key[6] <= '6' && v)
            b[key[6] - '1'] = static_cast<int>(std::clamp<int64_t>(*v, 0, kMaxSpots));
    }
    return b;
}

std::string format_bought(const Bought& b)
{
    std::string out = "; virtual-garages: the spots each garage was bought with. Written by the mod; a garage\n"
                      "; is never built smaller than this, so cars in its last spots keep a place.\n";
    for (int k = 0; k < kGarages; ++k)
        if (b[k] > 0)
            out += "garage" + std::to_string(k + 1) + " = " + std::to_string(b[k]) + "\n";
    return out;
}

int keep_bought_spots(Config& c, const Bought& b)
{
    int raised = 0;
    for (int k = 0; k < kGarages; ++k)
        if (b[k] > c.garages[k].spots) {
            c.garages[k].spots = b[k];
            ++raised;
        }
    return raised;
}

uint64_t checksum(const uint8_t* p, size_t n)
{
    uint64_t h = 0xCBF29CE484222325ull;
    for (size_t i = 0; i < n; ++i)
        h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}

} // namespace vg
