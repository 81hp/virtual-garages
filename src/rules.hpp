// The parts of virtual-garages that need no game: the ini, rows in sorted
// tables, the virtual parking spots, the slot lists, the phone's requests and
// when a purchase may go ahead. Tested by tests/rules_test.cpp.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace vg {

constexpr int kGarages = 6;   // fixed: their ids live in people's saves
constexpr int kMaxSpots = 10; // per garage; the game's own slot names go to 19, its spot lists hold 15
constexpr int kMinLayoutSlots = 5;

struct GarageDef {
    std::string name;
    int spots = 0;
    int64_t price = 0;
};

struct Config {
    bool enabled = true; // false: nothing is added to the game (bought garages are then missing!)
    bool shop = true;    // false: the phone app sells nothing; bought garages keep working
    std::array<GarageDef, kGarages> garages{};
};

Config default_config();
// Unknown keys and bad values fall back to the defaults; spots are clamped to
// 1..kMaxSpots, prices to 0..999,999,999.
Config parse_ini(std::string_view text);
int layout_slots(const Config& c); // how many car slots the garage item needs

uint32_t joaat(std::string_view s);
uint32_t spot_name(int i); // joaat("slotid_vehicle_<i>")
int spot_number(uint32_t name, int up_to = 20); // the i of a spot name, or -1

// Sorted tables (by the row's first u32).
struct Place {
    int src = -1;     // row index of `src`, -1 if absent
    int at = 0;       // where `dst` belongs
    bool present = false;
    bool sorted = true;
};
Place find(const uint8_t* rows, int n, uint32_t stride, uint32_t src, uint32_t dst);
void insert(uint8_t* rows, int n, uint32_t stride, int at, const uint8_t* row); // rows has room for n + 1

struct Swap {
    uint32_t from, to;
};
int swap_keys(uint8_t* p, size_t bytes, const Swap* swaps, int count);

// A place's points are 0x40 bytes: name, area, +0x10 x y z x, +0x20 heading,
// +0x24 kind. Ours: `spots` parking spots named v0.., copied from the
// template's first spot, then the template's other points, all moved by the
// same offset to the garage's virtual lot far outside the map. Points at
// (0, 0, 0) stay there. Returns the count written to out (room for
// spots + n), or 0 when the template has no spot v0.
constexpr uint32_t kPointSize = 0x40;
struct Vec {
    float x, y, z;
};
Vec virtual_lot(int garage);
int build_points(const uint8_t* tmpl, int n, int garage, int spots, uint8_t* out);

// The garage item's car slots: {name, 1, 0xFFFFFFFF} sorted by name.
struct Slot {
    uint32_t name, one, any;
};
int make_slots(int count, Slot* out);
// The slot item's price bundle list: {name ^ item, name, 0, 1, 0...} sorted
// by the first field; keeps the existing entries and adds the missing ones.
struct PriceSlot {
    uint32_t hash, name, zero, one, rest[4];
};
int make_price_slots(const PriceSlot* have, int n, uint32_t item, int count, PriceSlot* out);

// A phone-kit call: {"id":7,"app":"garages","fn":"vg.buy","args":[2]}.
struct Call {
    int64_t id = 0;
    std::string app, fn;
    std::optional<int64_t> arg0;
};
std::optional<Call> parse_call(std::string_view json);
std::string json_string(std::string_view s); // quoted and escaped

enum class BuyBlock {
    none,
    unknown_garage,
    not_ready,   // the game's data or the transaction parts are not there yet
    busy,        // another purchase is under way
    just_loaded, // a save was just loaded: what the player owns may not be known yet
    owned,
    shop_closed,
    no_bank,     // the bank could not be read
    too_poor,
};
BuyBlock can_buy(int garage, bool ready, bool busy, bool owned, bool shop, int64_t bank, int64_t price, bool settled = true);
const char* block_text(BuyBlock b);

uint64_t checksum(const uint8_t* p, size_t n); // FNV-1a

// ---- money: one purchase at a time, every dollar accounted for --------------------------------
// Per garage:
//   idle          nothing owed either way
//   waiting       the bank was charged and the award sent; waiting for the game to hand it over
//   refund_due    not handed over in time: the price goes back, retried until the bank takes it
//   refunded      refunded; if the garage still arrives within kLateWatch, it is charged again
//   recharge_due  it did arrive: charge again, retried until the bank takes it
// A suspected save load parks the ledger: no money moves. Once the load has settled, the bank
// decides: still exactly what our last booking left it at, then the money state is the same one
// and the purchase carries on; anything else means the load put the bank back as that save had
// it, and the purchase is dropped with no money moved.
enum class Stage { idle, waiting, refund_due, refunded, recharge_due };
struct Step {
    enum Kind { none, done, refund, recharge, expired } kind = none;
    int64_t money = 0; // what to add to the bank now (refund > 0, recharge < 0)
};
constexpr double kLateWatch = 120.0; // how long after a refund a late award is still charged
class Ledger {
public:
    bool busy() const;        // a purchase or a money move is under way (or parked)
    int busy_garage() const;  // which, or -1
    bool open() const;        // anything not idle
    Stage stage(int k) const { return stage_[k]; }
    // After the bank took `price` for garage k (and only then): it now waits for the award.
    void charged(int k, int64_t price, double now, double timeout, int64_t bank_after);
    // What garage k needs now. Call it each tick while the player is in the world.
    Step step(int k, bool owned, double now);
    // The result of the money move step() asked for, with the bank it left.
    void moved(int k, bool ok, double now, int64_t bank_after);
    // A save load is suspected: nothing moves until settle().
    void park();
    bool parked() const { return parked_; }
    // The load has settled and the bank reads `bank`: true = carried on, false = dropped.
    bool settle(int64_t bank);
    int64_t expected_bank() const { return expected_; }
    void forget_all();
private:
    std::array<Stage, kGarages> stage_{};
    std::array<int64_t, kGarages> amount_{};
    std::array<double, kGarages> deadline_{};
    bool parked_ = false;
    int64_t expected_ = -1; // the bank after our last booking
};

// After a save load the game fills the inventory a little later: no buying until then.
constexpr double kAfterLoadSeconds = 10.0;
bool settled(double now, double last_load);

// A table that looks wrong while the game is still loading is no proof: only when it keeps looking
// wrong for `seconds` and `times` checks in a row is it "not the table this build should have".
class BadGate {
public:
    BadGate(double seconds = 20.0, int times = 15) : seconds_(seconds), times_(times) {}
    bool bad(double now); // one more bad look; true once it is settled as bad
    void good() { count_ = 0; }
    int count() const { return count_; }
private:
    double seconds_, first_ = 0;
    int times_, count_ = 0;
};

// When to try the hooks again after VISE answered "busy". Each try can block the game's thread (VISE
// stops every thread to write the patch; if one can't be stopped it keeps trying for ~0.65 s), so:
// waits of 2, 4, 8, 16 s, then 30 s; a busy try that blocked over kSlowTry waits at least 30 s; at
// most kTryBudget seconds of busy tries per minute; and it gives up after kGiveUpAfter seconds or
// kMaxSlow slow busy tries. Hooks that went in never count against it: after a slow one, the rest
// follow a second later.
constexpr double kSlowTry = 0.1, kTryBudget = 0.3, kGiveUpAfter = 180.0;
constexpr int kMaxSlow = 3;
class HookRetry {
public:
    bool due(double now) const { return !gave_up_ && now < kGiveUpAfter && now >= next_; }
    // One round of tries ended: how long it blocked, and whether VISE answered busy.
    void attempted(double now, double seconds, bool busy);
    bool gave_up(double now) const { return gave_up_ || now >= kGiveUpAfter; }
    int tries() const { return tries_; }
    int slow() const { return slow_; }
private:
    double next_ = 0, window_ = 0, spent_ = 0;
    int tries_ = 0, slow_ = 0;
    bool gave_up_ = false;
};

// Spots a garage was ever bought with (virtual-garages-bought.txt, "garageN = spots"). A garage
// is never built with fewer, or the cars in its last spots would have nowhere to be.
using Bought = std::array<int, kGarages>;
Bought parse_bought(std::string_view text);
std::string format_bought(const Bought& b);
// Raises the ini's spots to what was bought; returns how many garages it raised.
int keep_bought_spots(Config& c, const Bought& b);

} // namespace vg
