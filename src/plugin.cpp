// virtual-garages: six buyable garages without a building. They are the
// game's own kind of garage, so the game counts their spots when you register
// a car, keeps the cars in them in your save with every upgrade, and the
// ScooterBros app delivers them like any other registered car. You buy them
// in the "Garages" phone app (phone-kit), paid from the bank.
//
// How: the game knows its properties from four sorted tables (items, price
// bundles, awards, places) and builds its property list from the places
// table. We add six rows to each, copied from a two-car garage the game has
// (item 72254FB4, award B6A273E0, place 05ED16A9) and given our own ids. A
// garage's capacity is the number of parking spots in its place: ours get 2,
// 3 or 5 (virtual-garages.ini), placed far outside the map. The game puts a
// garage's cars out only when it hears that the player entered the garage's
// area; ours share the template's area, and anything the game says about
// the player entering or leaving one of ours is dropped, so our cars are never
// put out anywhere. Buying = the game's own award transaction, after the bank
// is charged with VISE::_ADD_CASH.
//
// Learned from the probe run of 2026-12-23 (logs\virtual-garages-probe.txt):
// the four tables hold 27114 / 26696 / 2388 / 27 rows; capacity = the parking
// spots of the owned properties (9 = 1+0+2+1+1+1+1+1+1, the 9/9 the game
// showed); owned garages count for Lucia and Jason alike; and the Vice City
// Real Estate app walks a list of place ids of its own (it asked about six
// ids the game has no place for), so it cannot list ours: hence the app.
//
// The table layouts, the five hooked functions and the transaction come from
// ViceGarage's published research (github.com/vicegarage/vicegarage); its
// code checksums match game_scarlett_master.exe 1.0.2.1 here. This is our own
// implementation of that technique, with fewer moving parts: 10 spots at
// most, so the game's 15-entry spot lists and its 20 car slot names need no
// changes.

#include "rules.hpp"

#include <vise.hpp>
#include <vise_builtins.hpp>
#include <vise_game.hpp>
#include <vise_natives.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <share.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <initializer_list>
#include <fstream>
#include <mutex>
#include <span>
#include <sstream>
#include <string>
#include <vector>

namespace {

constexpr const char* kVersion = "1.0.0";

// ---- game data, build 1.0.2.1 ---------------------------------------------------------
constexpr uint32_t kLikeItem = 0x72254FB4, kLikeAward = 0xB6A273E0, kLikePlace = 0x05ED16A9;
// Ours: base + garage number 0..5. They are written into people's saves: never change them.
constexpr uint32_t kItem = 0x56474700, kAward = 0x564747A0, kPlace = 0x564747F0;
constexpr uint32_t kSlotItem = 0x87D55CDE; // the item whose slots hold the cars, shared with two-car garages

struct Table {
    const char* name;
    uint32_t global, rows_at, count_at, stride;
    uint32_t like, ours;
    int expect;
    bool in_place; // the global is {rows, count} itself; else it points at an object holding them
};
constexpr Table kTables[] = {{"items", 0xABB75A0, 0x58, 0x60, 0x68, kLikeItem, kItem, 27114, false},
                             {"price bundles", 0xABB9AA8, 0x18, 0x20, 0x40, kLikeItem, kItem, 26696, false},
                             {"awards", 0xABB81F8, 0x18, 0x20, 0x70, kLikeAward, kAward, 2388, false},
                             {"places", 0x7BD5BE8, 0, 8, 0x90, kLikePlace, kPlace, 27, true}};
constexpr int kItems = 0, kPrices = 1, kAwards = 2, kPlaces = 3;
constexpr uint32_t kList = 0x7BD5A40; // the property list built from the places: {rows 0x40, u16 count}

struct HookSite {
    const char* name;
    uint64_t rva;
    uint8_t start[16];
};
// The first 16 bytes of each, from game_scarlett_master.exe 1.0.2.1. None reads stack arguments.
constexpr HookSite kFree{"free places", 0x2B214B0, {0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xec, 0x28, 0x0f, 0xb7, 0x81, 0xa2, 0x00, 0x00, 0x00}};
constexpr HookSite kExit{"exit places", 0x2ABFE80, {0x56, 0x57, 0x53, 0x48, 0x83, 0xec, 0x20, 0x0f, 0xb7, 0x05, 0x64, 0x5d, 0x11, 0x05, 0x48, 0x85}};
constexpr HookSite kEnter{"area entered", 0x2B04760, {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x81, 0xec, 0x18}};
constexpr HookSite kLeave{"area left", 0x2B05CB0, {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x81, 0xec, 0xf8}};
constexpr HookSite kBuild{"build property list", 0x1EC5750, {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x81, 0xec, 0x08}};

// Natives.
constexpr uint64_t kQuantity = 0x0368842118780FA2ull;    // _INVENTORY_GET_ITEM_QUANTITY_WITH_ITEMID(owner, item, true)
constexpr uint64_t kBatchBySlot = 0x63DA4F4BDF9233AAull; // (owner, reason, -1) -> batch
constexpr uint64_t kAddRequest = 0x3478D513180FEE2Full;  // (batch, request)
constexpr uint64_t kBatchInfo = 0xDBEAF62AAB3C57DDull;   // (batch, info)
constexpr uint64_t kApply = 0x0F6ED769F4BE5742ull;       // (batch) -> token
constexpr uint64_t kStatus = 0x370F26D5ED02CF31ull;      // (owner, token) -> status
constexpr uint64_t kAddCash = 0x5649534543415331ull;     // VISE::_ADD_CASH(pathset, delta) -> balance or -1
constexpr uint32_t kBank = 0x545AA73A;                   // PATHSET_PLAYER_CURRENCY_BANK
constexpr int64_t kLucia = static_cast<int32_t>(0xC0000002u), kJason = static_cast<int32_t>(0xC0000003u);
constexpr uint32_t kReason = 0xC53CD33B, kRequestKind = 0x0537AEB1;

// Two type records a transaction request points to, found in the game's memory by their contents.
struct TypeRecord {
    uint64_t head, id, next;
};
constexpr TypeRecord kTypes[2] = {{0xC023ull, 0xC2C570759322BA5Bull, 0x00000C0710865695ull},
                                  {0x101ull, 0xB28E5FA5CA551F78ull, 0x00000B122CCB9152ull}};

// ---- state --------------------------------------------------------------------------------
struct State {
    vise::Host host{nullptr};
    vise_handle_t tick{}, sub{};
    uint8_t* base = nullptr;
    vg::Config cfg;
    std::atomic<bool> stop{false};

    // tables (keeper thread and the build hook; under table_mutex)
    std::mutex table_mutex;
    uint8_t* rows[4]{};          // our longer tables, while in
    uint8_t* places_were = nullptr;
    uint32_t places_were_n = 0;
    std::atomic<bool> tables_bad{false};
    std::atomic<int> loads{0};      // property list rebuilt with another count
    std::atomic<int> free_calls{0}; // the game freed its places: a save is being read (or the game ends)
    std::array<vg::BadGate, 4> bad_gate{}; // keeper thread
    std::array<int, 4> wrong_size{};       // last wrong count logged, per table
    std::array<const char*, 4> why_not{};  // why add() left a table alone last time
    std::array<const char*, 4> why_logged{}; // keeper thread: the last reason it logged
    // The build hook: how many save reads it saw, and whether the last one had our places in.
    std::atomic<int> builds{0};
    std::atomic<const char*> last_build_why{nullptr};

    // hooks
    std::array<vise_handle_t, 5> hooks{};
    std::array<bool, 5> placed{};
    std::atomic<bool> hooks_ready{false}, hooks_failed{false};
    // Placed by the keeper thread, which runs from start: the script tick only starts once a game script
    // runs, after the first save read, and the build hook has to be in before that.
    vg::HookRetry retry;     // keeper thread
    double hook_blocked = 0; // seconds spent in busy register_hook calls (keeper thread)
    ULONGLONG start_ms = 0;
    HANDLE keeper = nullptr;

    // type records (search thread)
    std::atomic<int> search{0}; // 0 not started, 1 running, 2 done
    std::atomic<uint64_t> type_at[2]{};
    std::atomic<int> type_hits[2]{};

    // tick thread only
    double clock = 0, since_look = 0, world_time = 0;
    double last_load = -1e9;    // g.clock of the last save load seen
    ULONGLONG last_tick_ms = 0; // wall clock of the last tick: a long gap is a loading screen
    uint64_t last_ped = 0;
    int seen_loads = -1, seen_free = 0, seen_dropped = 0;
    bool in_world = false;
    std::array<bool, vg::kGarages> owned{};
    vg::Ledger ledger;
    double next_money_try = 0;
    std::string message; // last result, for the app
    bool warned_inactive = false, warned_start = false, warned_buying = false;
    std::array<bool, vg::kGarages> warned_missing{};
    // The last purchase's transaction, watched while the ledger waits (log only).
    int watch = -1;
    uint64_t token = 0;
    double next_status = 0;
    int status_lines = 0;
    uint64_t last_status = ~0ull;
    bool checked_owning = false; // the ownership native checked once per session on a garage of the game's
    int64_t bank = -1;
    // virtual-garages-bought.txt: the spots each garage was bought with (any save)
    vg::Bought bought{};
    std::filesystem::path bought_path;

    std::mutex call_mutex;
    std::deque<vg::Call> calls; // from phone-kit, answered on the tick

    std::mutex log_mutex;
    FILE* file = nullptr;
};
State g;
// The transaction's request and info records: the game reads them while the batch is applied.
alignas(16) uint8_t g_request[0x80];
alignas(16) uint8_t g_info[0x80];

// ---- small helpers ---------------------------------------------------------------------
bool read(const void* src, void* dst, size_t n)
{
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), src, dst, n, &got) && got == n;
}
template <class T> T& at(uint8_t* p) { return *reinterpret_cast<T*>(p); }
uint8_t* alloc(size_t n) { return static_cast<uint8_t*>(VirtualAlloc(nullptr, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)); }
void release(void* p)
{
    if (p)
        VirtualFree(p, 0, MEM_RELEASE);
}
bool looks_like_pointer(uint64_t v) { return v >= 0x10000ull && v < 0x0000'8000'0000'0000ull && !(v & 7); }

void note(const std::string& text)
{
    SYSTEMTIME t{};
    GetLocalTime(&t);
    char stamp[32];
    std::snprintf(stamp, sizeof(stamp), "%04u-%02u-%02u %02u:%02u:%02u ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    std::lock_guard lock(g.log_mutex);
    if (g.file) {
        std::fputs((stamp + text + "\n").c_str(), g.file);
        std::fflush(g.file); // Alt+F4 leaves no clean shutdown
    }
}

// ---- tables ----------------------------------------------------------------------------
uint8_t* holder(const Table& t)
{
    uint8_t* h = g.base + t.global;
    if (t.in_place)
        return h;
    uint64_t p = 0;
    return read(h, &p, 8) && looks_like_pointer(p) ? reinterpret_cast<uint8_t*>(p) : nullptr;
}
bool ours_in(int i)
{
    uint8_t* h = holder(kTables[i]);
    uint64_t rows = 0;
    return g.rows[i] && h && read(h + kTables[i].rows_at, &rows, 8) && rows == reinterpret_cast<uint64_t>(g.rows[i]);
}

// Our ids instead of the template's, also inside the one-entry lists the row points to (copied, so the
// template keeps its own).
void rekey(uint8_t* row, uint32_t stride, int garage)
{
    const vg::Swap keys[] = {{kLikeItem, kItem + garage}, {kLikeAward, kAward + garage}, {kLikePlace, kPlace + garage}};
    vg::swap_keys(row, stride, keys, 3);
    for (uint32_t o = 8; o + 16 <= stride; o += 8) {
        const uint64_t p = at<uint64_t>(row + o);
        if (!looks_like_pointer(p) || at<uint32_t>(row + o + 8) != 0x00010001)
            continue;
        uint8_t* c = alloc(0x1000);
        if (c && read(reinterpret_cast<void*>(p), c, 0x80) && vg::swap_keys(c, 0x10, keys, 3))
            at<uint64_t>(row + o) = reinterpret_cast<uint64_t>(c);
        else
            release(c);
    }
}

// A place row of ours: the template's, with our points (see vg::build_points) and its own copy of
// the template's area list (+0x48, one entry of 0x10 bytes), so nothing of ours points into rows
// the game frees.
bool make_place(uint8_t* row, int garage)
{
    const uint16_t n = at<uint16_t>(row + 0x60);
    uint8_t tmpl[32 * vg::kPointSize];
    if (!n || n > 32 || !read(reinterpret_cast<void*>(at<uint64_t>(row + 0x58)), tmpl, size_t(n) * vg::kPointSize))
        return false;
    uint8_t zone[0x10];
    if (at<uint16_t>(row + 0x50) != 1 || !read(at<void*>(row + 0x48), zone, sizeof(zone)))
        return false;
    uint8_t* mem = alloc(size_t(vg::kMaxSpots + n) * vg::kPointSize + sizeof(zone));
    if (!mem)
        return false;
    const int m = vg::build_points(tmpl, n, garage, g.cfg.garages[garage].spots, mem);
    if (!m) {
        release(mem);
        return false;
    }
    uint8_t* zone_at = mem + size_t(vg::kMaxSpots + n) * vg::kPointSize;
    std::memcpy(zone_at, zone, sizeof(zone));
    at<void*>(row + 0x48) = zone_at;
    at<uint64_t>(row + 0x58) = reinterpret_cast<uint64_t>(mem);
    at<uint32_t>(row + 0x60) = static_cast<uint32_t>(m | m << 16);
    return true;
}

// A list the game reads while we change it: the longer list first, then the count, so a reader in
// between sees a good list a few entries short.
void set_list(uint8_t* where, void* list, int n)
{
    InterlockedExchange64(&at<LONG64>(where), reinterpret_cast<LONG64>(list));
    InterlockedExchange(&at<LONG>(where + 8), static_cast<LONG>(static_cast<uint32_t>(n) | static_cast<uint32_t>(n) << 16));
}

// The slot item's car slots, in its layout (item row +8 -> layout +0x18) and in its price bundle
// entry (row +0x20). Both list the game's own slot names, so every car already fits.
bool more_layout_slots(uint8_t* rows, int n)
{
    const vg::Place p = vg::find(rows, n, kTables[kItems].stride, kSlotItem, kSlotItem);
    if (p.src < 0)
        return false;
    uint8_t* layout = at<uint8_t*>(rows + size_t(p.src) * kTables[kItems].stride + 8);
    uint16_t have = 0;
    if (!looks_like_pointer(reinterpret_cast<uint64_t>(layout)) || !read(layout + 0x20, &have, 2) || !have)
        return false;
    const int want = vg::layout_slots(g.cfg);
    if (have >= want)
        return true; // done before
    auto* slots = reinterpret_cast<vg::Slot*>(alloc(sizeof(vg::Slot) * vg::kMaxSpots));
    if (!slots)
        return false;
    set_list(layout + 0x18, slots, vg::make_slots(want, slots));
    return true;
}
bool more_price_slots(uint8_t* rows, int n)
{
    const vg::Place p = vg::find(rows, n, kTables[kPrices].stride, kSlotItem, kSlotItem);
    if (p.src < 0)
        return false;
    uint8_t* row = rows + size_t(p.src) * kTables[kPrices].stride;
    uint8_t* entry = alloc(0x30 + sizeof(vg::PriceSlot) * (vg::kMaxSpots + 4));
    if (!entry)
        return false;
    vg::PriceSlot have[4];
    uint32_t count = 0;
    uint64_t list = 0;
    if (!read(at<void*>(row + 0x20), entry, 0x30) || at<uint32_t>(entry) != kSlotItem || (count = at<uint32_t>(entry + 0x10)) < 1 ||
        count > 4 || !read(entry + 0x18, &list, 8) || !read(reinterpret_cast<void*>(list), have, count * sizeof(vg::PriceSlot))) {
        release(entry);
        return false;
    }
    auto* out = reinterpret_cast<vg::PriceSlot*>(entry + 0x30);
    const int m = vg::make_price_slots(have, static_cast<int>(count), kSlotItem, vg::layout_slots(g.cfg), out);
    at<uint32_t>(entry + 0x10) = at<uint32_t>(entry + 0x14) = static_cast<uint32_t>(m);
    at<void*>(entry + 0x18) = out;
    at<void*>(row + 0x20) = entry; // our copy of the table: swapped in below with the rest
    return true;
}

// What add() found. Under table_mutex.
enum class Added { in, not_yet, bad };
double wall() { return static_cast<double>(GetTickCount64()) / 1000.0; }

Added add(int i)
{
    const Table& t = kTables[i];
    uint8_t* h = holder(t);
    uint64_t rows = 0;
    uint32_t nn = 0;
    if (!h || !read(h + t.rows_at, &rows, 8) || !read(h + t.count_at, &nn, 4) || !looks_like_pointer(rows))
        return g.why_not[i] = "the game has not made the table yet", Added::not_yet;
    const int n = static_cast<int>(nn & 0xFFFF);
    // The count first, before copying anything: a table still loading, or of another game build,
    // costs one small read per look and no copy.
    if (n != t.expect && n != t.expect + vg::kGarages) {
        if (n > 0 && n != g.wrong_size[i]) {
            g.wrong_size[i] = n;
            note(std::string(t.name) + ": " + std::to_string(n) + " rows, not the " + std::to_string(t.expect) +
                 " this build has (still loading, or another game build): waiting");
        }
        return g.why_not[i] = n ? "another row count" : "the table is still empty", Added::not_yet;
    }
    const size_t bytes = size_t(n) * t.stride;
    uint8_t* a = alloc(bytes + vg::kGarages * size_t(t.stride));
    if (!a)
        return g.why_not[i] = "out of memory", Added::not_yet;
    if (!read(reinterpret_cast<void*>(rows), a, bytes))
        return release(a), g.why_not[i] = "the rows could not be read", Added::not_yet;
    int there = 0;
    vg::Place p;
    for (int k = 0; k < vg::kGarages; ++k)
        there += (p = vg::find(a, n, t.stride, t.like, t.ours + k)).present;
    if (there == vg::kGarages && n == t.expect + vg::kGarages && p.sorted) { // ours already (a hot reload)
        release(a);
        g.rows[i] = reinterpret_cast<uint8_t*>(rows);
        g.bad_gate[i].good();
        return Added::in;
    }
    if (there || !p.sorted || p.src < 0 || n != t.expect) {
        release(a);
        g.why_not[i] = there ? "some of our rows are there already" : !p.sorted ? "the rows are not sorted yet" : "the template row is not there yet";
        if (g.bad_gate[i].bad(wall())) {
            if (!g.tables_bad.exchange(true))
                note(std::string("the ") + t.name + " table is not what this build should have (" + std::to_string(there) +
                     " of ours, sorted " + std::to_string(p.sorted) + ", template " + std::to_string(p.src) + ", " +
                     std::to_string(g.bad_gate[i].count()) + " looks): left alone");
        }
        return Added::bad;
    }
    g.bad_gate[i].good();
    if (i == kItems && !more_layout_slots(a, n))
        return release(a), g.why_not[i] = "the slot layout is not readable yet", Added::not_yet;
    if (i == kPrices && !more_price_slots(a, n))
        return release(a), g.why_not[i] = "the slot price entry is not readable yet", Added::not_yet;
    std::vector<uint8_t> like(a + size_t(p.src) * t.stride, a + size_t(p.src + 1) * t.stride);
    int m = n;
    for (int k = 0; k < vg::kGarages; ++k) {
        // Built again from the template every time: the game frees its places table with every save it
        // reads, and the template row points into it.
        std::vector<uint8_t> row = like;
        rekey(row.data(), t.stride, k);
        if (i == kPlaces && !make_place(row.data(), k))
            return release(a), g.why_not[i] = "a place could not be made", Added::not_yet;
        vg::insert(a, m, t.stride, vg::find(a, m, t.stride, t.like, t.ours + k).at, row.data());
        ++m;
    }
    if (t.in_place) {
        g.places_were = reinterpret_cast<uint8_t*>(rows);
        g.places_were_n = nn;
    }
    g.rows[i] = a;
    InterlockedExchange64(&at<LONG64>(h + t.rows_at), reinterpret_cast<LONG64>(a));
    InterlockedExchange(&at<LONG>(h + t.count_at), static_cast<LONG>(static_cast<uint32_t>(m) | static_cast<uint32_t>(m) << 16));
    g.why_not[i] = nullptr;
    note(std::string(t.name) + ": our 6 rows in (" + std::to_string(n) + " -> " + std::to_string(m) + "), " +
         std::to_string(static_cast<int>((GetTickCount64() - g.start_ms) / 1000)) + " s after start");
    return Added::in;
}

// The game's own places back, so the game only ever frees its own memory.
void take_places_out()
{
    std::lock_guard lock(g.table_mutex);
    if (!g.places_were || !ours_in(kPlaces))
        return;
    uint8_t* h = g.base + kTables[kPlaces].global;
    InterlockedExchange(&at<LONG>(h + 8), static_cast<LONG>(g.places_were_n)); // the shorter count first
    InterlockedExchange64(&at<LONG64>(h), reinterpret_cast<LONG64>(g.places_were));
    g.places_were = nullptr;
    g.rows[kPlaces] = nullptr;
}

// ---- hooks -----------------------------------------------------------------------------
using Fn4 = void*(void*, void*, void*, void*);
using Moved = void(uint32_t place, uint32_t kind, uint32_t who, uint32_t area);
Fn4 *o_build = nullptr, *o_free = nullptr, *o_exit = nullptr;
Moved *o_enter = nullptr, *o_leave = nullptr;

void* hk_build(void* a, void* b, void* c, void* d)
{
    uint16_t before = 0, after = 0;
    read(g.base + kList + 8, &before, 2);
    bool ours = false;
    const char* why = nullptr;
    std::string waiting;
    if (!g.stop.load() && g.cfg.enabled) {
        std::lock_guard lock(g.table_mutex);
        // If the keeper hasn't put our rows in yet, try here (the same checks: full count, sorted,
        // template there), so a table that became ready a moment ago isn't missed.
        for (int i = 0; i < kPlaces; ++i) {
            if (!ours_in(i) && add(i) != Added::in)
                waiting += std::string(waiting.empty() ? "" : "; ") + kTables[i].name + ": " +
                           (g.why_not[i] ? g.why_not[i] : "not in");
        }
        // The places go in now even when the game hasn't made its item tables yet (it reads the save
        // first, as seen in game), as ViceGarage does: the game's own places name items it hasn't loaded
        // at this point either, and the list it builds holds only ids. Our rows follow from the keeper.
        // Not when a table was found to be another build's: then our items may never come.
        if (!g.tables_bad.load() && !ours_in(kPlaces) && add(kPlaces) != Added::in)
            why = g.why_not[kPlaces] ? g.why_not[kPlaces] : "our places could not be made";
        else if (g.tables_bad.load() && !ours_in(kPlaces))
            why = "a game table is not what this build has";
        ours = ours_in(kPlaces);
    }
    g.last_build_why = ours ? nullptr : why;
    const int nth = g.builds.fetch_add(1) + 1;
    if (g.cfg.enabled && nth <= 20) // the game builds once per save read
        note("save read " + std::to_string(nth) + ", " + std::to_string(static_cast<int>((GetTickCount64() - g.start_ms) / 1000)) +
             " s after start: " + (ours ? std::string("our places in") : std::string("our places NOT in (") + (why ? why : "off") + ")") +
             (waiting.empty() ? "" : "; our rows follow (" + waiting + ")"));
    void* r = o_build(a, b, c, d);
    read(g.base + kList + 8, &after, 2);
    if (before != after)
        g.loads.fetch_add(1);
    return r;
}
void* hk_free(void* a, void* b, void* c, void* d)
{
    g.free_calls.fetch_add(1);
    take_places_out();
    return o_free(a, b, c, d);
}
void* hk_exit(void* a, void* b, void* c, void* d)
{
    g.free_calls.fetch_add(1);
    take_places_out();
    return o_exit(a, b, c, d);
}
// The game puts a garage's stored cars out when it hears the player came into the garage's area. Ours
// share the template's area, and an area speaks for one place only, so this should never come for ours;
// if it does, both the enter and the leave are dropped, so our cars are never put out at the virtual lot
// and the game never thinks the player is inside one of ours.
bool is_ours(uint32_t place) { return place - kPlace < static_cast<uint32_t>(vg::kGarages); }
std::atomic<int> g_dropped{0};
std::atomic<uint32_t> g_dropped_place{0}, g_dropped_area{0};
void hk_enter(uint32_t place, uint32_t kind, uint32_t who, uint32_t area)
{
    if (is_ours(place)) {
        g_dropped_place = place;
        g_dropped_area = area;
        g_dropped.fetch_add(1);
        return;
    }
    o_enter(place, kind, who, area);
}
void hk_leave(uint32_t place, uint32_t kind, uint32_t who, uint32_t area)
{
    if (is_ours(place)) {
        g_dropped_place = place;
        g_dropped_area = area;
        g_dropped.fetch_add(1);
        return;
    }
    o_leave(place, kind, who, area);
}

struct HookPlan {
    const HookSite* site;
    void* detour;
    void** original;
};
// The one that puts our places in comes last: never without the ones that take them out.
const HookPlan kPlan[5] = {{&kFree, reinterpret_cast<void*>(&hk_free), reinterpret_cast<void**>(&o_free)},
                           {&kExit, reinterpret_cast<void*>(&hk_exit), reinterpret_cast<void**>(&o_exit)},
                           {&kEnter, reinterpret_cast<void*>(&hk_enter), reinterpret_cast<void**>(&o_enter)},
                           {&kLeave, reinterpret_cast<void*>(&hk_leave), reinterpret_cast<void**>(&o_leave)},
                           {&kBuild, reinterpret_cast<void*>(&hk_build), reinterpret_cast<void**>(&o_build)}};

// One round over the hooks still out. Returns false when one was refused for good.
// One round over the hooks still out, stopping at the first busy answer or at a call that blocked over
// vg::kSlowTry (VISE stops every game thread to write a hook; when one can't be stopped it keeps
// trying for ~0.65 s, on this thread). Returns false when one was refused for good.
double now_s()
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart) / static_cast<double>(f.QuadPart);
}
bool place_hooks(double& blocked, bool& busy)
{
    blocked = 0;
    busy = false;
    for (size_t i = 0; i < 5; ++i) {
        if (g.placed[i])
            continue;
        if (i == 4 && !(g.placed[0] && g.placed[1] && g.placed[2] && g.placed[3]))
            return true;
        vise_hook_desc_v1 d{};
        d.size = sizeof(d);
        d.target_rva = kPlan[i].site->rva;
        d.detour = kPlan[i].detour;
        d.original = kPlan[i].original;
        d.expected = kPlan[i].site->start;
        d.expected_len = sizeof(kPlan[i].site->start);
        const double t0 = now_s();
        const auto st = g.host.register_hook(&d, &g.hooks[i]);
        const double took = now_s() - t0;
        blocked += took;
        if (st == VISE_OK) {
            g.placed[i] = true;
        } else if (st == VISE_ERR_UNAVAILABLE) {
            busy = true;
            g.hook_blocked += took;
            return true;
        } else {
            note(std::string("no hook on ") + kPlan[i].site->name + " (status " + std::to_string(st) +
                 "): another mod hooks it, or this is not game build 1.0.2.1. Garages stay off.");
            return false;
        }
        if (took > vg::kSlowTry)
            return true; // that one blocked the game a while: the next one another time
    }
    return true;
}

// Placed at start, then from the tick on vg::HookRetry's schedule while VISE answers busy.
double since_start() { return static_cast<double>(GetTickCount64() - g.start_ms) / 1000.0; }

// Keeper thread only.
void try_hooks()
{
    if (g.stop.load() || g.hooks_ready.load() || g.hooks_failed.load())
        return;
    const double now = since_start();
    if (g.retry.gave_up(now)) {
        g.hooks_failed = true;
        note("hooks: gave up after " + std::to_string(g.retry.tries()) + " busy answers (" + std::to_string(g.retry.slow()) +
             " slow, " + std::to_string(static_cast<int>(g.hook_blocked * 1000)) +
             " ms blocked in all): VISE could not patch the game just now. Virtual garages are NOT ACTIVE this session; restart the game");
        g.host.log(VISE_LOG_WARN, "virtual-garages: hooks could not be placed (VISE busy); not active this session");
        return;
    }
    if (!g.retry.due(now))
        return;
    double blocked = 0;
    bool busy = false;
    const auto before = std::count(g.placed.begin(), g.placed.end(), true);
    if (!place_hooks(blocked, busy)) {
        g.hooks_failed = true;
        return;
    }
    if (std::all_of(g.placed.begin(), g.placed.end(), [](bool b) { return b; })) {
        g.hooks_ready = true;
        note("hooks placed: 5 of 5, " + std::to_string(static_cast<int>(now)) + " s after start");
        return;
    }
    const auto in = std::count(g.placed.begin(), g.placed.end(), true);
    if (in != before) // at most 4 lines: a slow but working VISE places a few per try
        note("hooks: " + std::to_string(in) + " of 5 in, " + std::to_string(static_cast<int>(blocked * 1000)) + " ms, " +
             std::to_string(static_cast<int>(now)) + " s after start; the rest next try");
    g.retry.attempted(now, blocked, busy);
    if (busy && g.retry.tries() == 1)
        note("hooks: VISE is busy (" + std::to_string(static_cast<int>(blocked * 1000)) +
             " ms); trying again after 2, 4, 8, 16, then every 30 s, for up to 3 minutes");
}

// ---- the keeper thread: the hooks, and our item, price and award rows, from game start on -----------
// Both must be in before the first save is read, so this runs from the start (menus and loading screens
// included, when the script tick doesn't run yet) and puts the rows back whenever the game reads its
// tables again. The rows need no hook. The places go in from the build hook, only while the game reads
// them.
DWORD WINAPI keeper(void*)
{
    while (!g.stop.load()) {
        try_hooks();
        bool all = true, bad = false;
        {
            std::lock_guard lock(g.table_mutex);
            for (int i = 0; i < kPlaces; ++i) {
                if (ours_in(i))
                    continue;
                const Added r = add(i);
                all &= r == Added::in;
                bad |= r == Added::bad;
                // Each new reason once: the log shows when each table became ready, next to the save read.
                if (r != Added::in && g.why_not[i] && g.why_not[i] != g.why_logged[i]) {
                    g.why_logged[i] = g.why_not[i];
                    note(std::string(kTables[i].name) + ": waiting, " + g.why_not[i] + " (" +
                         std::to_string(static_cast<int>((GetTickCount64() - g.start_ms) / 1000)) + " s after start)");
                }
            }
        }
        // A table that looks wrong is copied at most once a second; one still loading costs a small read.
        Sleep(bad ? 1000 : all ? 50 : 10);
    }
    return 0;
}

// ---- type records (about a few seconds; its own thread) --------------------------------------
void search_range(const uint64_t* p, const uint64_t* e)
{
    __try {
        for (; p + 4 <= e; ++p)
            for (int t = 0; t < 2; ++t)
                if (p[2] == kTypes[t].id && p[3] == kTypes[t].next && p[1] == kTypes[t].head && !p[0]) {
                    g.type_at[t] = reinterpret_cast<uint64_t>(p);
                    g.type_hits[t].fetch_add(1);
                }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
DWORD WINAPI search(void*)
{
    MEMORY_BASIC_INFORMATION m;
    for (uint8_t* a = nullptr; !g.stop.load() && VirtualQuery(a, &m, sizeof(m)) == sizeof(m);) {
        uint8_t* next = static_cast<uint8_t*>(m.BaseAddress) + m.RegionSize;
        if (m.State == MEM_COMMIT && m.Type != MEM_IMAGE && m.Protect == PAGE_READWRITE)
            search_range(static_cast<const uint64_t*>(m.BaseAddress), reinterpret_cast<const uint64_t*>(next));
        if (next <= a)
            break;
        a = next;
    }
    note("transaction type records found " + std::to_string(g.type_hits[0].load()) + " and " +
         std::to_string(g.type_hits[1].load()) + " time(s) (1 and 1 needed)");
    g.search = 2;
    return 0;
}
bool types_ok() { return g.search.load() == 2 && g.type_hits[0].load() == 1 && g.type_hits[1].load() == 1; }

// ---- tick: ownership, purchases, the phone ----------------------------------------------------
vise::game::NativeInvoker natives() { return vise::game::NativeInvoker(g.host); }

bool owned(int k)
{
    const auto inv = natives();
    for (const int64_t who : {kLucia, kJason})
        if (inv.try_call<int64_t>(kQuantity, who, kItem + static_cast<uint32_t>(k), true).value_or(0) > 0)
            return true;
    return false;
}
int64_t add_cash(int64_t delta) { return natives().try_call<int64_t>(kAddCash, kBank, delta).value_or(-1); }

// A native call with VISE's answer kept, for the purchase log: "failed" and "returned 0" are different
// things (try_call turns both into the fallback value).
struct Raw {
    vise_status_t st = VISE_ERR_UNAVAILABLE;
    uint64_t v = 0;
    uint32_t n = 0;
};
Raw raw(uint64_t hash, std::initializer_list<uint64_t> args)
{
    vise::NativeCall nc;
    for (const uint64_t a : args)
        (void)nc.push_u64(a);
    Raw r;
    r.st = g.host.invoke_native(hash, nc);
    r.v = nc.return_u64();
    r.n = nc.ctx.return_count;
    return r;
}
uint64_t arg(int64_t v) { return static_cast<uint64_t>(v); }
uint64_t arg(const void* p) { return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(p)); }
std::string show(const Raw& r)
{
    char b[96];
    std::snprintf(b, sizeof(b), "status %d, %u returned, 0x%llX (%d)", static_cast<int>(r.st), r.n, static_cast<unsigned long long>(r.v),
                  static_cast<int>(static_cast<int32_t>(r.v)));
    return b;
}
std::string hex(uint64_t v)
{
    char b[24];
    std::snprintf(b, sizeof(b), "0x%llX", static_cast<unsigned long long>(v));
    return b;
}
// What the ownership native says about item for both characters, with VISE's status.
std::string quantities(uint32_t item)
{
    return "Lucia: " + show(raw(kQuantity, {arg(kLucia), item, 1})) + "; Jason: " + show(raw(kQuantity, {arg(kJason), item, 1}));
}
// The garages are in the game: owned ones count and keep their cars.
bool garages_in()
{
    return g.cfg.enabled && g.hooks_ready.load() && !g.tables_bad.load() && ours_in(kItems) && ours_in(kPrices) && ours_in(kAwards) &&
           ours_in(kPlaces);
}
// Fallback: the game built its property list for this save without our places (the hooks came too late,
// or the places couldn't be made): they go in with the next save read. The build function's arguments are unknown, so calling
// it ourselves to rebuild now isn't safe.
bool needs_load()
{
    uint16_t listed = 0;
    return g.cfg.enabled && g.hooks_ready.load() && !g.tables_bad.load() && g.in_world && g.clock - g.last_load >= 5.0 &&
           ours_in(kItems) && ours_in(kPrices) && ours_in(kAwards) && !ours_in(kPlaces) && read(g.base + kList + 8, &listed, 2) &&
           listed > 0;
}
constexpr const char* kLoadOnce = "Load your save once to finish setup. Virtual garages were not ready when this save was read.";
// Why the places are out, for the log.
std::string load_reason()
{
    if (g.builds.load() == 0)
        return "the hooks went in after this save was read";
    const char* w = g.last_build_why.load();
    return w ? w : "our places went out again";
}
// ...and one can be bought now.
bool ready() { return garages_in() && types_ok() && g.in_world; }
bool settled() { return g.in_world && vg::settled(g.clock, g.last_load); }
// Bought one of ours in this save, or (virtual-garages-bought.txt) in any save.
bool owner()
{
    for (int k = 0; k < vg::kGarages; ++k)
        if (g.owned[k] || g.bought[k] > 0)
            return true;
    return false;
}

void save_bought()
{
    const auto tmp = std::filesystem::path(g.bought_path).concat(".tmp");
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out << vg::format_bought(g.bought);
    out.close(); // the write is only known to have worked once the file is closed
    if (out.fail())
        return note("could not write " + tmp.filename().string() + ": " + g.bought_path.filename().string() + " left as it was");
    if (!MoveFileExW(tmp.c_str(), g.bought_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        note("could not replace " + g.bought_path.filename().string());
}
void record_bought(int k)
{
    if (g.bought[k] >= g.cfg.garages[k].spots)
        return;
    g.bought[k] = g.cfg.garages[k].spots;
    save_bought();
    note(g.cfg.garages[k].name + ": bought with " + std::to_string(g.bought[k]) + " spots; it is never built with fewer");
}

void reply(int64_t id, bool ok, const std::string& v_json)
{
    g.host.emit_event("phone_kit.reply", "{\"id\":" + std::to_string(id) + ",\"ok\":" + (ok ? "true" : "false") + ",\"v\":" + v_json + "}");
}

std::string list_json()
{
    int own = 0, total = 0;
    std::string items;
    for (int k = 0; k < vg::kGarages; ++k) {
        const auto& d = g.cfg.garages[k];
        total += d.spots;
        own += g.owned[k] ? d.spots : 0;
        if (k)
            items += ",";
        items += "{\"i\":" + std::to_string(k) + ",\"name\":" + vg::json_string(d.name) + ",\"spots\":" + std::to_string(d.spots) +
                 ",\"price\":" + std::to_string(d.price) + ",\"owned\":" + (g.owned[k] ? "true" : "false") + "}";
    }
    const bool r = ready();
    // Always the real reason; only the short waits end in "...", and the app stops waiting on those
    // after a minute.
    std::string why;
    if (!g.cfg.enabled)
        why = "Virtual garages are off in virtual-garages.ini.";
    else if (g.hooks_failed.load() || g.tables_bad.load())
        why = "Virtual garages could not start this session. See logs\\virtual-garages.txt.";
    else if (!r && needs_load())
        why = kLoadOnce;
    else if (!r && !g.hooks_ready.load())
        why = "Waiting for VISE to place the hooks (it was busy)...";
    else if (!r && !(ours_in(kItems) && ours_in(kPrices) && ours_in(kAwards)))
        why = "Waiting for the game's data...";
    else if (!r && !ours_in(kPlaces))
        why = "Waiting for the save to finish loading...";
    else if (g.search.load() == 2 && !types_ok())
        why = "Buying is unavailable this session. See logs\\virtual-garages.txt.";
    else if (!r)
        why = "Getting ready (a few seconds)...";
    return "{\"ready\":" + std::string(r ? "true" : "false") + ",\"shop\":" + (g.cfg.shop ? "true" : "false") +
           ",\"bank\":" + std::to_string(g.bank) + ",\"own_spots\":" + std::to_string(own) + ",\"all_spots\":" + std::to_string(total) +
           ",\"buying\":" + std::to_string(g.ledger.busy_garage()) + ",\"message\":" + vg::json_string(g.message) +
           ",\"why\":" + vg::json_string(why) + ",\"garages\":[" + items + "]}";
}

void start_buy(const vg::Call& c)
{
    const int k = c.arg0 ? static_cast<int>(*c.arg0) : -1;
    const bool in_range = k >= 0 && k < vg::kGarages;
    g.bank = add_cash(0);
    // Ownership asked again right before charging, and only once the save has settled: right after a
    // load the inventory may not say yet what the player owns.
    const vg::BuyBlock b = vg::can_buy(k, ready(), g.ledger.busy(), in_range && owned(k), g.cfg.shop, g.bank,
                                       in_range ? g.cfg.garages[k].price : 0, settled());
    if (b != vg::BuyBlock::none) {
        reply(c.id, false, vg::json_string(vg::block_text(b)));
        return;
    }
    const int64_t price = g.cfg.garages[k].price;
    const int64_t after = add_cash(-price);
    if (after < 0) { // -1: the native did nothing
        note("purchase of garage " + std::to_string(k + 1) + ": charging the bank failed, nothing bought");
        reply(c.id, false, vg::json_string("The bank refused the payment. Nothing was charged."));
        return;
    }
    g.bank = after;
    g.message.clear();
    // The award transaction, as the game makes one: a batch for Lucia (owned garages count for both),
    // one request naming our award, and the info record.
    std::memset(g_request, 0, sizeof(g_request));
    std::memset(g_info, 0, sizeof(g_info));
    at<uint64_t>(g_request) = g.type_at[0].load();
    at<uint32_t>(g_request + 0x08) = kReason;
    at<uint32_t>(g_request + 0x10) = kRequestKind;
    at<uint32_t>(g_request + 0x14) = kAward + static_cast<uint32_t>(k);
    at<uint64_t>(g_info) = g.type_at[1].load();
    const std::string who = "purchase of garage " + std::to_string(k + 1) + " (" + g.cfg.garages[k].name + ", $" + std::to_string(price) +
                            ", award " + hex(kAward + static_cast<uint32_t>(k)) + ", item " + hex(kItem + static_cast<uint32_t>(k)) + "): ";
    const Raw batch = raw(kBatchBySlot, {arg(kLucia), arg(static_cast<int32_t>(kReason)), arg(int64_t{-1})});
    // The batch is an i32 collection id. In this inventory API (as in RDR2's scripts) -1 means none and 0 is
    // the first id: the 0 seen in game was most likely a good batch, wrongly refused by the old check.
    // ViceGarage goes on with whatever it gets. Ownership within 20 s decides; else refunded.
    if (batch.st != VISE_OK || static_cast<int32_t>(batch.v) < 0) { // nothing can arrive: refund at once (through the ledger, so a failed refund is retried)
        g.ledger.charged(k, price, g.clock, 0.0, after);
        note(who + "bank charged (now " + std::to_string(after) + ") but the transaction call " +
             (batch.st != VISE_OK ? "failed" : "gave no batch") + " (batch: " + show(batch) + "): refunding");
        reply(c.id, false, vg::json_string("The game refused the purchase. Your money is being refunded."));
        return;
    }
    const Raw request = raw(kAddRequest, {batch.v, arg(g_request)});
    const Raw info = raw(kBatchInfo, {batch.v, arg(g_info)});
    const Raw apply = raw(kApply, {batch.v});
    g.ledger.charged(k, price, g.clock, 20.0, after); // only now: a refused charge leaves the old state as it was
    g.watch = k;
    g.token = apply.v;
    g.next_status = g.clock;
    g.status_lines = 0;
    g.last_status = ~0ull;
    note(who + "bank charged (now " + std::to_string(after) + "); request type " + hex(g.type_at[0].load()) + ", info type " +
         hex(g.type_at[1].load()) + "; batch: " + show(batch) + "; add request: " + show(request) + "; info: " + show(info) +
         "; apply: " + show(apply));
    reply(c.id, true, "{\"started\":true}");
}

// Moves the money the ledger asks for. Only in the world: during a loading screen the bank can't be
// booked, and a load forgets the ledger anyway.
int g_money_fails = 0;
void poll_money()
{
    if (!g.in_world)
        return;
    for (int k = 0; k < vg::kGarages; ++k) {
        const vg::Stage st = g.ledger.stage(k);
        if (st == vg::Stage::idle)
            continue;
        const bool moving = st == vg::Stage::refund_due || st == vg::Stage::recharge_due;
        if (moving && g.clock < g.next_money_try)
            continue;
        const bool own = st == vg::Stage::waiting || st == vg::Stage::refunded ? owned(k) : false;
        // The transaction's state while we wait, each change once (at most 10 lines a purchase).
        if (k == g.watch && st == vg::Stage::waiting && g.clock >= g.next_status && g.status_lines < 10) {
            g.next_status = g.clock + 1.0;
            const Raw s = raw(kStatus, {arg(kLucia), g.token});
            const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(s.st)) << 32) ^ s.v;
            if (key != g.last_status) {
                g.last_status = key;
                ++g.status_lines;
                note("purchase of garage " + std::to_string(k + 1) + ": transaction state (token " + hex(g.token) + "): " + show(s));
            }
        }
        const vg::Step step = g.ledger.step(k, own, g.clock);
        if (k == g.watch && (step.kind == vg::Step::done || step.kind == vg::Step::refund)) {
            note("purchase of garage " + std::to_string(k + 1) + ": ownership check now: " + quantities(kItem + static_cast<uint32_t>(k)));
            g.watch = -1;
        }
        const auto& d = g.cfg.garages[k];
        const std::string who = "purchase of garage " + std::to_string(k + 1) + ": ";
        if (step.kind == vg::Step::expired) {
            note(who + "no late arrival within " + std::to_string(static_cast<int>(vg::kLateWatch)) + " s of the refund: closed");
        } else if (step.kind == vg::Step::done) {
            g.owned[k] = true;
            record_bought(k);
            g.message = d.name + " is yours: +" + std::to_string(d.spots) + " spots.";
            note(who + "owned");
        } else if (step.kind == vg::Step::refund || step.kind == vg::Step::recharge) {
            const int64_t now = add_cash(step.money);
            const bool ok = now >= 0;
            g.ledger.moved(k, ok, g.clock, now);
            const bool refund = step.kind == vg::Step::refund;
            if (ok) {
                g_money_fails = 0;
                g.bank = now;
                g.message = refund ? "The purchase didn't go through. Your $" + std::to_string(step.money) + " was refunded."
                                   : d.name + " arrived after all and is yours; it was charged again.";
                note(who + (refund ? "not owned in time, refunded $" : "arrived after the refund, charged again $") +
                     std::to_string(refund ? step.money : -step.money) + " (bank now " + std::to_string(now) + ")");
            } else {
                g.next_money_try = g.clock + 1.0;
                g.message = refund ? "The purchase didn't go through. Refunding your $" + std::to_string(step.money) + "..."
                                   : d.name + " arrived after the refund. Charging it again...";
                if (g_money_fails++ == 0)
                    note(who + (refund ? "refund" : "charge") + " refused by the bank for now: retrying every second");
            }
        }
    }
}

void handle_calls()
{
    std::deque<vg::Call> calls;
    {
        std::lock_guard lock(g.call_mutex);
        calls.swap(g.calls);
    }
    for (const auto& c : calls) {
        if (c.fn == "vg.list") {
            g.bank = add_cash(0);
            reply(c.id, true, list_json());
        } else if (c.fn == "vg.buy") {
            start_buy(c);
        } else {
            reply(c.id, false, vg::json_string("unknown call " + c.fn));
        }
    }
}

// How many of ours the game's property list holds, and how many of those it counts (owned).
struct Listed {
    int known = 0, counted = 0;
};
Listed listed()
{
    Listed l;
    uint64_t rows = 0;
    uint16_t n = 0;
    if (!read(g.base + kList, &rows, 8) || !read(g.base + kList + 8, &n, 2) || !looks_like_pointer(rows))
        return l;
    for (int i = 0; i < n; ++i) {
        uint32_t r[3];
        if (read(reinterpret_cast<uint8_t*>(rows) + size_t(i) * 0x40, r, sizeof(r)) && r[0] - kItem < static_cast<uint32_t>(vg::kGarages)) {
            ++l.known;
            l.counted += r[2] != 0;
        }
    }
    return l;
}

// A load is suspected: money in flight is parked (see vg::Ledger) until the load has settled. Every
// load is logged with its cause, so the first sessions show whether false ones happen; a cause that
// repeats more than 20 times a minute (a ped handle that keeps changing) is counted instead.
void on_load(const std::string& why)
{
    static std::string last_why;
    static double since = -1e9;
    static int same = 0, quiet = 0;
    if (why != last_why || g.clock - since >= 60.0) {
        if (quiet)
            note("load: " + last_why + " (" + std::to_string(quiet) + " more not logged)");
        last_why = why;
        since = g.clock;
        same = quiet = 0;
    }
    if (++same <= 20)
        note("load: " + why + (g.ledger.open() ? "; a purchase is parked until the load settles" : "") + "; buying waits " +
             std::to_string(static_cast<int>(vg::kAfterLoadSeconds)) + " s");
    else
        ++quiet;
    g.ledger.park();
    g.last_load = g.clock;
}

// Once the load has settled, the bank says whether it was a real one.
void settle_parked()
{
    if (!g.ledger.parked() || !settled())
        return;
    const int64_t bank = add_cash(0);
    if (bank < 0)
        return; // can't be read yet: next tick
    const int64_t expected = g.ledger.expected_bank();
    const int busy = g.ledger.busy_garage();
    if (g.ledger.settle(bank)) {
        note("parked purchase carries on: the bank is still $" + std::to_string(bank) + " as our last booking left it (no real load)");
    } else {
        note("LOAD during a purchase (garage " + std::to_string(busy + 1) + "): dropped, no money moved; the bank is $" + std::to_string(bank) +
             ", our last booking left $" + std::to_string(expected) + ", so this is another money state");
        g.message.clear();
    }
}

// Load signals, checked at the top of every tick, before any money moves: the game freed its places (it
// reads them with every save), the player appeared after a loading screen, the player is another ped (a
// reload or a character switch), or the game did not tick for a long time.
void detect_load(ULONGLONG gap_ms)
{
    const auto inv = natives();
    const auto ped = vise::game::Player::local(inv).ped_handle();
    const bool in_world = ped.valid();
    const uint64_t pid = ped.lo ^ (ped.hi * 0x9E3779B97F4A7C15ull);
    if (in_world && !g.in_world && g.search.load() == 0) {
        g.search = 1;
        if (HANDLE t = CreateThread(nullptr, 0, &search, nullptr, 0, nullptr))
            CloseHandle(t);
        else
            g.search = 0;
    }
    if (const int f = g.free_calls.load(); f != g.seen_free) {
        g.seen_free = f;
        on_load("the game freed its places (a save is read)");
    }
    if (in_world && !g.in_world)
        on_load("the player appeared");
    else if (in_world && g.last_ped && pid != g.last_ped)
        on_load("the player is another ped");
    if (gap_ms > 30'000) // long, so a pause menu that stops the tick isn't one
        on_load("the game did not tick for " + std::to_string(gap_ms / 1000) + " s");
    if (in_world)
        g.last_ped = pid;
    g.in_world = in_world;
}

// Real places whose area entry is the same as one of ours: an event the game sends for our place may
// have been meant for them.
std::string places_sharing_area(uint32_t ours)
{
    std::string out;
    const uint8_t* h = g.base + kTables[kPlaces].global;
    uint64_t rows = 0;
    uint16_t n = 0;
    if (!read(h, &rows, 8) || !read(h + 8, &n, 2) || !looks_like_pointer(rows) || n > 64)
        return out;
    std::vector<uint8_t> t(size_t(n) * 0x90);
    if (!read(reinterpret_cast<void*>(rows), t.data(), t.size()))
        return out;
    auto zone_of = [&](const uint8_t* row, uint8_t* z) {
        return at<uint16_t>(const_cast<uint8_t*>(row) + 0x50) >= 1 && read(at<void*>(const_cast<uint8_t*>(row) + 0x48), z, 0x10);
    };
    uint8_t mine[0x10];
    const uint8_t* our_row = nullptr;
    for (int i = 0; i < n; ++i)
        if (at<uint32_t>(t.data() + size_t(i) * 0x90) == ours)
            our_row = t.data() + size_t(i) * 0x90;
    if (!our_row || !zone_of(our_row, mine))
        return out;
    for (int i = 0; i < n; ++i) {
        const uint8_t* row = t.data() + size_t(i) * 0x90;
        uint8_t z[0x10];
        if (!is_ours(at<uint32_t>(const_cast<uint8_t*>(row))) && zone_of(row, z) && !std::memcmp(z, mine, sizeof(z))) {
            char id[16];
            std::snprintf(id, sizeof(id), "%08X", at<uint32_t>(const_cast<uint8_t*>(row)));
            out += (out.empty() ? "" : " ") + std::string(id);
        }
    }
    return out;
}

void look()
{
    if (!g.in_world)
        return;
    g.world_time += 1.0;
    bool changed = g.seen_loads != g.loads.load();
    g.seen_loads = g.loads.load();
    for (int k = 0; k < vg::kGarages; ++k) {
        const bool now = owned(k);
        if (now != g.owned[k]) {
            note(g.cfg.garages[k].name + (now ? ": owned" : ": not owned"));
            changed = true;
        }
        g.owned[k] = now;
        if (now)
            record_bought(k);
    }
    if (changed) {
        const Listed l = listed();
        note("property list: " + std::to_string(l.known) + " of our 6 listed, " + std::to_string(l.counted) + " counted as owned; save reads " +
             std::to_string(g.seen_loads));
    }
    if (const int d = g_dropped.load(); d != g.seen_dropped) {
        g.seen_dropped = d;
        const uint32_t place = g_dropped_place.load();
        const std::string shared = places_sharing_area(place);
        char where[64];
        std::snprintf(where, sizeof(where), "place %08X, area %08X", place, g_dropped_area.load());
        note(std::string(shared.empty() ? "" : "WARN ") + "area events for our garages dropped: " + std::to_string(d) + " (last " + where + ")" +
             (shared.empty() ? "" : "; the same area belongs to game garage(s) " + shared +
                                        ": if the game meant one of those, its stored cars may not be put out there"));
    }

    // Warnings, each once. Without our rows a save that owns one of ours may drop it when saved: an owner
    // is told at once. Without the type records only buying is off: the log and the app say so.
    const bool broken = g.hooks_failed.load() || g.tables_bad.load();
    const bool not_in = !garages_in();
    const bool load_once = needs_load();
    if (!g.warned_inactive && owner() && (broken || (not_in && g.clock - g.last_load >= 5.0))) {
        g.warned_inactive = true;
        (void)vise::subtitle::show(g.host,
                                   load_once ? "Virtual garages missed this save's start. Load your save again before you save."
                                             : "Virtual garages could not start. If this save owns one, don't save: quit and see logs\\virtual-garages.txt.",
                                   20000);
        note(std::string("NOT ACTIVE while you own a virtual garage: hooks ") + (g.hooks_ready.load() ? "in" : "out") + ", tables " +
             (g.tables_bad.load() ? "unknown" : "ok") + ", places " + (ours_in(kPlaces) ? "in" : "out") + ". Don't save.");
    }
    if (!g.warned_start && !owner() && (broken || (not_in && (load_once || g.world_time > 60)))) {
        g.warned_start = true;
        (void)vise::subtitle::show(g.host,
                                   load_once ? "Virtual garages: load your save once to finish setup."
                                             : "Virtual garages could not start. See logs\\virtual-garages.txt.",
                                   10000);
        note(std::string(load_once ? "NEEDS A SAVE LOAD (" + load_reason() + "): hooks " : "NOT ACTIVE: hooks ") + (g.hooks_ready.load() ? "in" : "out") + ", tables " +
             (g.tables_bad.load() ? "unknown" : "ok") + ", places " + (ours_in(kPlaces) ? "in" : "out"));
    }
    // Once a session: does the ownership native answer at all? Asked about the game's own garage we copy,
    // which a story save usually owns, so a purchase log can be read against it.
    if (!g.checked_owning && settled()) {
        g.checked_owning = true;
        note("ownership native on the game's garage " + hex(kLikeItem) + ": " + quantities(kLikeItem));
    }
    // Bought earlier (virtual-garages-bought.txt) but this save doesn't own it, with everything in: the
    // save may have lost it, or it is an older save. Either way the player hears it before saving over it.
    if (!not_in && settled()) {
        for (int k = 0; k < vg::kGarages; ++k) {
            if (g.warned_missing[k] || g.bought[k] <= 0 || g.owned[k])
                continue;
            g.warned_missing[k] = true;
            note("MISSING: " + g.cfg.garages[k].name + " was bought earlier, but this save doesn't own it (an older save, or the save lost it)");
            if (std::count(g.warned_missing.begin(), g.warned_missing.end(), true) == 1)
                (void)vise::subtitle::show(g.host,
                                           ("Virtual garages: this save doesn't own " + g.cfg.garages[k].name +
                                            ", bought earlier. If it should, don't save; see logs\\virtual-garages.txt.")
                                               .c_str(),
                                           15000);
        }
    }
    if (!g.warned_buying && !not_in && g.search.load() == 2 && !types_ok()) {
        g.warned_buying = true;
        note("buying unavailable this session: the transaction type records were not found exactly once");
    }
}

// Off (enabled = false), or this VISE can't run the garages: only the owner's warning.
void look_inactive()
{
    const auto inv = natives();
    if (!vise::game::Player::local(inv).ped_handle().valid())
        return;
    for (int k = 0; k < vg::kGarages; ++k)
        g.owned[k] = g.owned[k] || owned(k);
    if (g.warned_inactive || !owner())
        return;
    g.warned_inactive = true;
    (void)vise::subtitle::show(g.host,
                               g.cfg.enabled ? "Virtual garages can't run on this VISE. If this save owns one, don't save: see logs\\virtual-garages.txt."
                                             : "Virtual garages are off (enabled = false). If this save owns one, don't save: it would lose it.",
                               20000);
    note("NOT ACTIVE while you own a virtual garage (or did in another save). Don't save.");
}

void VISE_CALL on_tick(void*, double dt)
{
    const ULONGLONG ms = GetTickCount64();
    const ULONGLONG gap_ms = g.last_tick_ms ? ms - g.last_tick_ms : 0;
    g.last_tick_ms = ms;
    g.clock += dt;
    g.since_look += dt;
    try {
        if (!g.base) { // inactive
            if (g.since_look >= 1.0) {
                g.since_look = 0;
                look_inactive();
            }
            return;
        }
        detect_load(gap_ms); // first: no money moves in a tick that may belong to another save
        settle_parked();
        handle_calls();
        poll_money();
        if (g.since_look >= 1.0) {
            g.since_look = 0;
            look();
        }
    } catch (...) {
    }
}

void VISE_CALL on_call(void*, vise_str_view_t name, vise_str_view_t payload)
{
    (void)name;
    try {
        auto c = vg::parse_call(std::string_view(payload.data, payload.len));
        if (!c || c->app != "garages")
            return;
        std::lock_guard lock(g.call_mutex);
        if (g.calls.size() < 64)
            g.calls.push_back(std::move(*c));
    } catch (...) {
    }
}

// ---- setup -------------------------------------------------------------------------------
std::filesystem::path module_dir()
{
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&module_dir), &self))
        return {};
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(self, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0)
            return {};
        if (n < buf.size()) {
            buf.resize(n);
            break;
        }
        buf.resize(buf.size() * 2);
    }
    return std::filesystem::path(buf).parent_path();
}

} // namespace

VISE_PLUGIN_ENTRY(const vise_host_api_v1* host, vise_plugin_info_v1* info)
{
    const vise::Host api(host);
    if (const auto st = api.check(); st != VISE_OK)
        return st;
    if (g.host)
        return VISE_ERR_ALREADY_REGISTERED;
    if (const auto st = vise::fill_info(info, "virtual-garages", kVersion, "local"); st != VISE_OK)
        return st;
    g.host = api;
    const auto dir = module_dir();
    if (dir.empty()) {
        api.log(VISE_LOG_WARN, "virtual-garages: cannot find its own folder; doing nothing");
        return VISE_OK;
    }
    std::ifstream in(dir / "virtual-garages.ini", std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    g.cfg = vg::parse_ini(text.str());
    g.bought_path = dir / "virtual-garages-bought.txt";
    {
        std::ifstream b(g.bought_path, std::ios::binary);
        std::stringstream bt;
        bt << b.rdbuf();
        g.bought = vg::parse_bought(bt.str());
    }
    const vg::Config asked = g.cfg;
    vg::keep_bought_spots(g.cfg, g.bought);

    const auto log_path = dir.parent_path().parent_path() / "logs" / "virtual-garages.txt";
    std::error_code ec;
    std::filesystem::create_directories(log_path.parent_path(), ec);
    if (std::filesystem::exists(log_path, ec) && std::filesystem::file_size(log_path, ec) > 4u * 1024 * 1024)
        std::filesystem::rename(log_path, std::filesystem::path(log_path).concat(".old"), ec);
    g.file = _wfsopen(log_path.c_str(), L"ab", _SH_DENYWR);
    std::string summary;
    for (const auto& d : g.cfg.garages)
        summary += " " + d.name + " +" + std::to_string(d.spots) + " $" + std::to_string(d.price) + ";";
    note(std::string("==== virtual-garages ") + kVersion + " start: " + (g.cfg.enabled ? "on" : "OFF") + ", shop " +
         (g.cfg.shop ? "on" : "off") + ";" + summary);
    for (int k = 0; k < vg::kGarages; ++k)
        if (g.cfg.garages[k].spots != asked.garages[k].spots)
            note(g.cfg.garages[k].name + ": the ini asks for " + std::to_string(asked.garages[k].spots) + " spots, but it was bought with " +
                 std::to_string(g.cfg.garages[k].spots) + ": keeping " + std::to_string(g.cfg.garages[k].spots) +
                 " so no stored car loses its spot");

    // Inactive: no rows, no hooks. The tick still runs, to warn a player who owns one of ours.
    auto inactive = [&](const char* why) {
        note(why);
        api.log(VISE_LOG_WARN, std::string("virtual-garages: ") + why);
        if (api.has_natives() && api.register_tick(&on_tick, nullptr, &g.tick) != VISE_OK)
            note("no game tick either: no warning on screen");
        return VISE_OK;
    };
    if (!g.cfg.enabled)
        return inactive("off (enabled = false): garages bought earlier are missing this session");
    vise_target_image_info_v1 img{};
    img.size = sizeof(img);
    if (!api.has_hooks() || !api.has_events() || api.target_image(&img) != VISE_OK || !img.base_address || img.image_size < 0xABBA000u)
        return inactive("this VISE lacks hooks, events or the game image: garages off");
    g.base = reinterpret_cast<uint8_t*>(img.base_address);
    // The keeper thread places the hooks (VISE checks each function's first bytes: another game build
    // refuses them all) and puts our rows in.
    g.start_ms = GetTickCount64();
    if (api.subscribe_event("phone_kit.call", &on_call, nullptr, &g.sub) != VISE_OK)
        note("could not listen to the phone: the Garages app will not answer");
    if (api.register_tick(&on_tick, nullptr, &g.tick) != VISE_OK)
        note("no game tick: nothing can be bought");
    g.keeper = CreateThread(nullptr, 0, &keeper, nullptr, 0, nullptr);
    if (!g.keeper) {
        g.hooks_failed = true;
        note("could not start the keeper thread: no hooks, no rows, garages off");
    }
    api.log(VISE_LOG_INFO, std::string("virtual-garages ") + kVersion + ": started, log in logs\\virtual-garages.txt");
    return VISE_OK;
}

VISE_PLUGIN_SHUTDOWN(const vise_host_api_v1* host)
{
    if (g.host.get() != host)
        return;
    g.stop = true;
    // The keeper may be in a register_hook or a table copy; let it finish before anything is undone.
    if (g.keeper) {
        if (WaitForSingleObject(g.keeper, 3000) != WAIT_OBJECT_0)
            note("shutdown: the keeper thread did not stop within 3 s");
        CloseHandle(g.keeper);
        g.keeper = nullptr;
    }
    if (g.tick.id)
        (void)g.host.unregister_tick(g.tick);
    if (g.sub.id)
        (void)g.host.unsubscribe_event(g.sub);
    // VISE has removed our hooks: give the game its own places back before it frees them.
    if (g.base)
        take_places_out();
    note("shutdown");
    std::lock_guard lock(g.log_mutex);
    if (g.file) {
        std::fclose(g.file);
        g.file = nullptr;
    }
}
