// Offline test for virtual-garages.asi: loads the real module with a fake VISE host and a fake game
// image holding the four tables at their real sizes (27114 / 26696 / 2388 / 27 rows), the template
// garage as the probe saw it, the shared slot item, the property list, a bank and the award
// transaction. Then it buys through the phone-kit event, as the Garages app does.
//
//   mod_harness.exe <virtual-garages.asi> <empty work dir> <mode>
//   modes: normal, off, ownedoff, busy, refused, never, late, badtable, shopoff, notypes,
//          retry, loadmid, refundfail, shrink, transient, loadrace, falseload, chargefail, stuck, slowok,
//          notick, latebuild, earlybuild, buildrace, lost, ownedearly, batchzero, batchfail, batchnone

#include "rules.hpp"

#include <vise.h>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

int g_failures = 0;
void check(bool ok, const std::string& what)
{
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok)
        ++g_failures;
}

std::string g_mode;
template <class T> T peek(const void* at)
{
    T v;
    std::memcpy(&v, at, sizeof(T));
    return v;
}
template <class T> void poke(void* at, T v) { std::memcpy(at, &v, sizeof(T)); }
uint8_t* heap(size_t n) { return static_cast<uint8_t*>(VirtualAlloc(nullptr, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)); }

// ---- the fake game image -------------------------------------------------------------------
constexpr uint64_t kImageSize = 0x0AF42000ull;
uint8_t* g_image = nullptr;
void commit(uint64_t rva, size_t len)
{
    VirtualAlloc(g_image + (rva & ~0xFFFull), ((rva & 0xFFFull) + len + 0xFFF) & ~0xFFFull, MEM_COMMIT, PAGE_READWRITE);
}

constexpr uint32_t kTplItem = 0x72254FB4, kTplAward = 0xB6A273E0, kTplPlace = 0x05ED16A9, kSlotItem = 0x87D55CDE;
constexpr uint32_t kOurItem = 0x56474700, kOurAward = 0x564747A0, kOurPlace = 0x564747F0;
constexpr uint32_t kZone = 0x06242333;

uint8_t* g_items_obj = nullptr;
uint8_t* g_prices_obj = nullptr;
uint8_t* g_awards_obj = nullptr;
uint8_t* g_places_rows = nullptr; // the game's own, freed on the next save read
uint8_t* g_tpl_points = nullptr;
uint8_t* g_tpl_zone = nullptr;
uint8_t* g_slot_layout = nullptr;
uint8_t* g_award_list = nullptr; // the template award's one-entry list
uint8_t* g_list_rows = nullptr;  // the property list

// n sorted rows with keys spread out, plus the given special keys.
uint8_t* make_table(int n, uint32_t stride, const std::vector<uint32_t>& special)
{
    std::set<uint32_t> keys(special.begin(), special.end());
    for (uint32_t k = 0x00100000; static_cast<int>(keys.size()) < n; k += 0x9E37)
        if (k - kOurItem > 0x100u) // never one of ours
            keys.insert(k);
    uint8_t* rows = heap(size_t(n) * stride);
    int i = 0;
    for (uint32_t k : keys)
        poke(rows + size_t(i++) * stride, k);
    return rows;
}
uint8_t* row_of(uint8_t* rows, int n, uint32_t stride, uint32_t key)
{
    for (int i = 0; i < n; ++i)
        if (peek<uint32_t>(rows + size_t(i) * stride) == key)
            return rows + size_t(i) * stride;
    return nullptr;
}
void set_table(uint8_t* obj, uint32_t rows_at, uint32_t count_at, uint8_t* rows, int n)
{
    poke<uint64_t>(obj + rows_at, reinterpret_cast<uint64_t>(rows));
    poke<uint32_t>(obj + count_at, static_cast<uint32_t>(n | n << 16));
}

void put_point(uint8_t* p, uint32_t name, float x, float y, float z, float heading, uint32_t kind)
{
    poke(p, name);
    poke(p + 0x10, x);
    poke(p + 0x14, y);
    poke(p + 0x18, z);
    poke(p + 0x1C, x);
    poke(p + 0x20, heading);
    poke(p + 0x24, kind);
}

// A save read: the game reads its places again, into new memory.
uint8_t* read_places()
{
    uint8_t* rows = make_table(27, 0x90, {kTplPlace, 0x03000001, 0x06000001});
    uint8_t* t = row_of(rows, 27, 0x90, kTplPlace);
    poke<uint32_t>(t + 8, kTplItem);
    poke<uint64_t>(t + 0x48, reinterpret_cast<uint64_t>(g_tpl_zone));
    poke<uint16_t>(t + 0x50, 1);
    poke<uint64_t>(t + 0x58, reinterpret_cast<uint64_t>(g_tpl_points));
    poke<uint32_t>(t + 0x60, 7u | 7u << 16);
    poke<uint32_t>(row_of(rows, 27, 0x90, 0x03000001) + 8, 0x03A8C82A); // an owned garage of the player
    return rows;
}

void build_image(bool bad_table)
{
    g_image = static_cast<uint8_t*>(VirtualAlloc(nullptr, kImageSize, MEM_RESERVE, PAGE_NOACCESS));

    // the template's points, as the probe logged them
    g_tpl_points = heap(0x1000);
    put_point(g_tpl_points + 0x000, 0x6AFFE656, 1665.0f, 450.0f, 2.5f, 0.0f, 1);
    put_point(g_tpl_points + 0x040, vg::spot_name(0), 1659.9f, 446.1f, 2.0f, 1.35f, 0x4A9327BF);
    put_point(g_tpl_points + 0x080, vg::spot_name(1), 1658.4f, 439.1f, 2.0f, 1.35f, 0x4A9327BF);
    put_point(g_tpl_points + 0x0C0, 0x98C52740, 1670.0f, 446.1f, 3.0f, 0.0f, 2);
    put_point(g_tpl_points + 0x100, 0xE1F3A794, 1650.0f, 440.0f, 2.0f, 0.0f, 3);
    put_point(g_tpl_points + 0x140, 0xBB01AB4B, 0.0f, 0.0f, 0.0f, 0.0f, 4);
    put_point(g_tpl_points + 0x180, 0xAD3E0FC4, 0.0f, 0.0f, 0.0f, 0.0f, 5);
    g_tpl_zone = heap(0x100);
    poke<uint32_t>(g_tpl_zone, kZone);

    // items: the template garage and the slot item with its layout (two car slots)
    g_items_obj = heap(0x100);
    const int n_items = bad_table ? 27115 : 27114;
    uint8_t* items = make_table(n_items, 0x68, {kTplItem, kSlotItem, 0x03A8C82A});
    g_slot_layout = heap(0x1000);
    uint8_t* slots = heap(0x1000);
    vg::Slot two[2];
    vg::make_slots(2, two);
    std::memcpy(slots, two, sizeof(two));
    poke<uint64_t>(g_slot_layout + 0x18, reinterpret_cast<uint64_t>(slots));
    poke<uint32_t>(g_slot_layout + 0x20, 2u | 2u << 16);
    poke<uint64_t>(row_of(items, n_items, 0x68, kSlotItem) + 8, reinterpret_cast<uint64_t>(g_slot_layout));
    poke<uint64_t>(row_of(items, n_items, 0x68, kTplItem) + 8, reinterpret_cast<uint64_t>(g_slot_layout));
    set_table(g_items_obj, 0x58, 0x60, items, n_items);
    commit(0xABB75A0, 8);
    poke<uint64_t>(g_image + 0xABB75A0, reinterpret_cast<uint64_t>(g_items_obj));

    // price bundles: the slot item's entry lists the two slots
    g_prices_obj = heap(0x100);
    uint8_t* prices = make_table(26696, 0x40, {kTplItem, kSlotItem});
    uint8_t* entry = heap(0x100);
    uint8_t* plist = heap(0x100);
    vg::PriceSlot ps[2] = {{vg::spot_name(0) ^ kSlotItem, vg::spot_name(0), 0, 1, {}}, {vg::spot_name(1) ^ kSlotItem, vg::spot_name(1), 0, 1, {}}};
    if (ps[1].hash < ps[0].hash)
        std::swap(ps[0], ps[1]);
    std::memcpy(plist, ps, sizeof(ps));
    poke<uint32_t>(entry, kSlotItem);
    poke<uint32_t>(entry + 0x10, 2);
    poke<uint32_t>(entry + 0x14, 2);
    poke<uint64_t>(entry + 0x18, reinterpret_cast<uint64_t>(plist));
    poke<uint64_t>(row_of(prices, 26696, 0x40, kSlotItem) + 0x20, reinterpret_cast<uint64_t>(entry));
    set_table(g_prices_obj, 0x18, 0x20, prices, 26696);
    commit(0xABB9AA8, 8);
    poke<uint64_t>(g_image + 0xABB9AA8, reinterpret_cast<uint64_t>(g_prices_obj));

    // awards: the template award points at a one-entry list naming the garage item
    g_awards_obj = heap(0x100);
    uint8_t* awards = make_table(2388, 0x70, {kTplAward});
    g_award_list = heap(0x1000);
    poke<uint32_t>(g_award_list, kTplItem);
    uint8_t* a = row_of(awards, 2388, 0x70, kTplAward);
    poke<uint64_t>(a + 0x18, reinterpret_cast<uint64_t>(g_award_list));
    poke<uint32_t>(a + 0x20, 0x00010001);
    set_table(g_awards_obj, 0x18, 0x20, awards, 2388);
    commit(0xABB81F8, 8);
    poke<uint64_t>(g_image + 0xABB81F8, reinterpret_cast<uint64_t>(g_awards_obj));

    // places, in place
    commit(0x7BD5BE8, 0x10);
    g_places_rows = read_places();
    poke<uint64_t>(g_image + 0x7BD5BE8, reinterpret_cast<uint64_t>(g_places_rows));
    poke<uint32_t>(g_image + 0x7BD5BF0, 27u | 27u << 16);

    // the property list
    commit(0x7BD5A40, 0x10);
    g_list_rows = heap(0x10000);
    poke<uint64_t>(g_image + 0x7BD5A40, reinterpret_cast<uint64_t>(g_list_rows));
}

// ---- the game's inventory and bank ------------------------------------------------------
std::map<uint32_t, int> g_owned; // item -> 1, for Lucia and Jason alike (shared, as the game's garages are)
std::atomic<int64_t> g_bank{1'000'000};
std::atomic<bool> g_cash_broken{false};   // refunds (positive bookings) fail, as during a loading screen
std::atomic<bool> g_charge_broken{false}; // charges (negative bookings) fail
uint64_t g_ped = 0x55;
int g_applies = 0;
uint32_t g_request_award = 0;
uint64_t g_request_type = 0, g_info_type = 0;
uint64_t g_type_records = 0;
int g_subtitles = 0;

constexpr uint64_t kQuantity = 0x0368842118780FA2ull, kBatchBySlot = 0x63DA4F4BDF9233AAull, kAddRequest = 0x3478D513180FEE2Full,
                   kBatchInfo = 0xDBEAF62AAB3C57DDull, kApply = 0x0F6ED769F4BE5742ull, kStatus = 0x370F26D5ED02CF31ull,
                   kAddCash = 0x5649534543415331ull, kSubtitle = 0x5649534553554231ull;

vise_status_t VISE_CALL host_invoke(void*, uint64_t hash, vise_native_ctx_v1* c)
{
    c->return_count = 2;
    c->returns[0] = g_ped; // a player ped
    c->returns[1] = 0x66;
    if (hash == kQuantity) {
        c->return_count = 1;
        const auto who = static_cast<uint32_t>(c->args[0]);
        c->returns[0] = (who == 0xC0000002u || who == 0xC0000003u) && g_owned.count(static_cast<uint32_t>(c->args[1])) ? 1 : 0;
    } else if (hash == kAddCash) {
        c->return_count = 1;
        if (static_cast<uint32_t>(c->args[0]) != 0x545AA73Au) {
            c->returns[0] = static_cast<uint64_t>(-1);
            return VISE_OK;
        }
        if ((g_cash_broken && static_cast<int64_t>(c->args[1]) > 0) || (g_charge_broken && static_cast<int64_t>(c->args[1]) < 0)) {
            c->returns[0] = static_cast<uint64_t>(-1);
            return VISE_OK;
        }
        const int64_t now = std::clamp<int64_t>(g_bank.load() + static_cast<int64_t>(c->args[1]), 0, 999'999'999);
        g_bank = now;
        c->returns[0] = static_cast<uint64_t>(now);
    } else if (hash == kBatchBySlot) {
        if (g_mode == "batchfail")
            return VISE_ERR_UNAVAILABLE; // the call itself fails
        c->return_count = 1;
        if (g_mode == "batchnone") {
            c->returns[0] = 0xFFFFFFFFu; // -1 as an i32: no batch
            return VISE_OK;
        }
        // batchzero: the game answers 0, and the transaction still goes through (0 is a handle like any other)
        c->returns[0] = static_cast<uint32_t>(c->args[0]) == 0xC0000002u && g_mode != "batchzero" ? 0xBA7C4 : 0;
    } else if (hash == kAddRequest) {
        const auto* r = reinterpret_cast<const uint8_t*>(c->args[1]);
        g_request_type = peek<uint64_t>(r);
        g_request_award = peek<uint32_t>(r + 0x14);
        check(peek<uint32_t>(r + 8) == 0xC53CD33B && peek<uint32_t>(r + 0x10) == 0x0537AEB1 && c->args[0] == (g_mode == "batchzero" ? 0u : 0xBA7C4u),
              "request: reason, kind and batch as the game makes them");
    } else if (hash == kBatchInfo) {
        g_info_type = peek<uint64_t>(reinterpret_cast<const uint8_t*>(c->args[1]));
    } else if (hash == kApply) {
        ++g_applies;
        c->return_count = 1;
        c->returns[0] = 0x70C3;
        const bool grants = g_mode == "retry" ? g_applies >= 2
                                              : g_mode != "never" && g_mode != "late" && g_mode != "loadmid" && g_mode != "refundfail" &&
                                                    g_mode != "loadrace" && g_mode != "falseload" && g_mode != "chargefail";
        if (grants && g_request_award - kOurAward < 6)
            g_owned[kOurItem + (g_request_award - kOurAward)] = 1;
    } else if (hash == kStatus) {
        c->return_count = 1;
        c->returns[0] = 3;
    } else if (hash == kSubtitle) {
        ++g_subtitles;
        c->return_count = 1;
        c->returns[0] = 1;
    }
    return VISE_OK;
}

// ---- the game's functions the mod hooks ----------------------------------------------------
// The plugin places its hooks from its keeper thread: the map is shared with the test's thread.
std::map<uint64_t, void*> g_detours;
SRWLOCK g_detour_lock = SRWLOCK_INIT;
struct DetourLock {
    DetourLock() { AcquireSRWLockExclusive(&g_detour_lock); }
    ~DetourLock() { ReleaseSRWLockExclusive(&g_detour_lock); }
    DetourLock(const DetourLock&) = delete;
    DetourLock& operator=(const DetourLock&) = delete;
};
size_t detours_size()
{
    DetourLock lock;
    return g_detours.size();
}
bool detours_has(uint64_t rva)
{
    DetourLock lock;
    return g_detours.count(rva) != 0;
}
void* detour_at(uint64_t rva)
{
    DetourLock lock;
    const auto it = g_detours.find(rva);
    return it == g_detours.end() ? nullptr : it->second;
}
int g_frees = 0, g_freed_ours = 0, g_enters = 0;
uint32_t g_last_enter = 0;

void* fake_build(void*, void*, void*, void*) // lists every place; counted when its item is owned
{
    const auto* rows = reinterpret_cast<const uint8_t*>(peek<uint64_t>(g_image + 0x7BD5BE8));
    const int n = peek<uint16_t>(g_image + 0x7BD5BF0);
    for (int i = 0; i < n; ++i) {
        uint8_t* out = g_list_rows + size_t(i) * 0x40;
        std::memset(out, 0, 0x40);
        const uint32_t item = peek<uint32_t>(rows + size_t(i) * 0x90 + 8);
        poke(out, item);
        poke<uint32_t>(out + 8, g_owned.count(item) ? 2 : 0);
        poke(out + 0x28, peek<uint32_t>(rows + size_t(i) * 0x90));
    }
    poke<uint16_t>(g_image + 0x7BD5A48, static_cast<uint16_t>(n));
    return nullptr;
}
void* fake_free(void*, void*, void*, void*) // frees the places table it has: must be its own
{
    ++g_frees;
    if (reinterpret_cast<uint8_t*>(peek<uint64_t>(g_image + 0x7BD5BE8)) != g_places_rows ||
        peek<uint16_t>(g_image + 0x7BD5BF0) != 27)
        ++g_freed_ours;
    VirtualFree(g_places_rows, 0, MEM_RELEASE); // a freed template row must not be used after this
    g_places_rows = read_places();
    poke<uint64_t>(g_image + 0x7BD5BE8, reinterpret_cast<uint64_t>(g_places_rows));
    poke<uint32_t>(g_image + 0x7BD5BF0, 27u | 27u << 16);
    return nullptr;
}
void* fake_exit(void* a, void* b, void* c, void* d) { return fake_free(a, b, c, d); }
void fake_enter(uint32_t place, uint32_t, uint32_t, uint32_t)
{
    ++g_enters;
    g_last_enter = place;
}

std::atomic<int> g_register_calls{0};
std::atomic<bool> g_hooks_open{true}; // latebuild/notick: VISE answers busy while closed
double g_register_seconds = 0; // time spent inside register_hook (stuck: VISE can't suspend a thread)
vise_status_t VISE_CALL host_register_hook(void*, const vise_hook_desc_v1* d, vise_handle_t* out)
{
    ++g_register_calls;
    if (d->expected_len != 16 || !d->expected || !d->original)
        return VISE_ERR_INVALID_ARG;
    if ((g_mode == "busy" || g_mode == "notick") && g_register_calls <= 3)
        return VISE_ERR_UNAVAILABLE;
    if (!g_hooks_open.load())
        return VISE_ERR_UNAVAILABLE;
    if (g_mode == "slowok")
        Sleep(150); // a healthy but slow VISE: each hook takes 150 ms and goes in
    if (g_mode == "stuck") {
        Sleep(650);
        g_register_seconds += 0.65;
        return VISE_ERR_UNAVAILABLE;
    }
    if (g_mode == "refused" && d->target_rva == 0x2B05CB0)
        return VISE_ERR_ALREADY_REGISTERED;
    DetourLock lock;
    if (g_detours.count(d->target_rva))
        return VISE_ERR_ALREADY_REGISTERED;
    void* orig = nullptr;
    switch (d->target_rva) {
    case 0x1EC5750: orig = reinterpret_cast<void*>(&fake_build); break;
    case 0x2B214B0: orig = reinterpret_cast<void*>(&fake_free); break;
    case 0x2ABFE80: orig = reinterpret_cast<void*>(&fake_exit); break;
    case 0x2B04760:
    case 0x2B05CB0: orig = reinterpret_cast<void*>(&fake_enter); break;
    default: return VISE_ERR_INVALID_ARG;
    }
    *d->original = orig;
    g_detours[d->target_rva] = d->detour;
    *out = {static_cast<uint32_t>(g_detours.size()), 1}; // under the detour lock already
    return VISE_OK;
}
vise_status_t VISE_CALL host_unregister_hook(void*, vise_handle_t) { return VISE_OK; }

using Fn4 = void*(void*, void*, void*, void*);
using Moved = void(uint32_t, uint32_t, uint32_t, uint32_t);
void game_build()
{
    if (void* d = detour_at(0x1EC5750))
        reinterpret_cast<Fn4*>(d)(nullptr, nullptr, nullptr, nullptr);
    else
        fake_build(nullptr, nullptr, nullptr, nullptr);
}
void game_free()
{
    if (void* d = detour_at(0x2B214B0))
        reinterpret_cast<Fn4*>(d)(nullptr, nullptr, nullptr, nullptr);
    else
        fake_free(nullptr, nullptr, nullptr, nullptr);
}

// ---- the rest of the host ------------------------------------------------------------------
vise_tick_fn g_tick = nullptr;
vise_event_fn g_on_event = nullptr;
std::vector<std::string> g_replies;

void VISE_CALL host_log(void*, vise_log_level_t, vise_str_view_t) {}
vise_status_t VISE_CALL host_register_tick(void*, vise_tick_fn fn, void*, vise_handle_t* out)
{
    g_tick = fn;
    *out = {1, 1};
    return VISE_OK;
}
vise_status_t VISE_CALL host_unregister_tick(void*, vise_handle_t)
{
    g_tick = nullptr;
    return VISE_OK;
}
vise_status_t VISE_CALL host_query(void*, vise_str_view_t name, int32_t* present)
{
    const std::string n(name.data, name.len);
    *present = (n == "hooks" || n == "natives" || n == "events") ? 1 : 0;
    return VISE_OK;
}
vise_status_t VISE_CALL host_subscribe(void*, vise_str_view_t name, vise_event_fn fn, void*, vise_handle_t* out)
{
    check(std::string(name.data, name.len) == "phone_kit.call", "listens to phone_kit.call");
    g_on_event = fn;
    *out = {9, 1};
    return VISE_OK;
}
vise_status_t VISE_CALL host_unsubscribe(void*, vise_handle_t)
{
    g_on_event = nullptr;
    return VISE_OK;
}
vise_status_t VISE_CALL host_emit(void*, vise_str_view_t name, vise_str_view_t payload, uint32_t)
{
    if (std::string(name.data, name.len) == "phone_kit.reply")
        g_replies.emplace_back(payload.data, payload.len);
    return VISE_OK;
}
vise_status_t VISE_CALL host_target_image(void*, vise_target_image_info_v1* out)
{
    out->base_address = reinterpret_cast<uint64_t>(g_image);
    out->image_size = kImageSize;
    out->coff_timestamp = 0;
    out->build = {"1.0.2.1", 7};
    return VISE_OK;
}

// The plugin's GetTickCount64 (its import is patched): real time plus what the test skipped ahead.
std::atomic<uint64_t> g_skipped_ms{0};
ULONGLONG WINAPI fake_tick_count() { return GetTickCount64() + g_skipped_ms.load(); }
bool patch_tick_count(HMODULE mod)
{
    auto* b = reinterpret_cast<uint8_t*>(mod);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(b + reinterpret_cast<const IMAGE_DOS_HEADER*>(b)->e_lfanew);
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    int patched = 0;
    for (auto* imp = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(b + dir.VirtualAddress); dir.Size && imp->Name; ++imp) {
        auto* names = reinterpret_cast<const IMAGE_THUNK_DATA*>(b + imp->OriginalFirstThunk);
        auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(b + imp->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal))
                continue;
            const auto* by = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(b + names->u1.AddressOfData);
            if (std::strcmp(reinterpret_cast<const char*>(by->Name), "GetTickCount64") != 0)
                continue;
            DWORD old = 0;
            VirtualProtect(&slots->u1.Function, sizeof(void*), PAGE_READWRITE, &old);
            slots->u1.Function = reinterpret_cast<ULONGLONG>(&fake_tick_count);
            VirtualProtect(&slots->u1.Function, sizeof(void*), old, &old);
            ++patched;
        }
    }
    return patched > 0;
}

// Each game tick is 0.1 s of game time and of the plugin's clock.
void tick(double seconds)
{
    for (double t = 0; t < seconds; t += 0.1) {
        g_skipped_ms += 100;
        if (g_tick)
            g_tick(nullptr, 0.1);
        Sleep(2);
    }
}
// Menus and loading screens: time passes, but no script tick runs (VISE waits for a game script).
void no_tick(double seconds)
{
    for (double t = 0; t < seconds; t += 0.1) {
        g_skipped_ms += 100;
        Sleep(2);
    }
}
std::string read_file(const fs::path& p)
{
    std::ifstream in(p, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}
bool has(const std::string& hay, const std::string& needle) { return hay.find(needle) != std::string::npos; }
size_t count(const std::string& hay, const std::string& needle)
{
    size_t n = 0;
    for (size_t pos = hay.find(needle); pos != std::string::npos; pos = hay.find(needle, pos + 1))
        ++n;
    return n;
}
// Waits (real time) for the keeper thread.
bool wait_for(const fs::path& log, const std::string& what, int need = 1, int ms = 8000)
{
    for (int t = 0; t < ms; t += 20) {
        if (static_cast<int>(count(read_file(log), what)) >= need)
            return true;
        Sleep(20);
    }
    return false;
}
std::string call(int id, const std::string& fn, const std::string& args = "[]")
{
    const std::string p = "{\"id\":" + std::to_string(id) + ",\"app\":\"garages\",\"fn\":\"" + fn + "\",\"args\":" + args + "}";
    g_replies.clear();
    g_on_event(nullptr, {"phone_kit.call", 14}, {p.data(), p.size()});
    tick(0.2);
    return g_replies.empty() ? std::string() : g_replies.back();
}

uint8_t* table_row(uint8_t* obj, uint32_t rows_at, uint32_t count_at, uint32_t stride, uint32_t key, int* n_out = nullptr)
{
    auto* rows = reinterpret_cast<uint8_t*>(peek<uint64_t>(obj + rows_at));
    const int n = peek<uint16_t>(obj + count_at);
    if (n_out)
        *n_out = n;
    return row_of(rows, n, stride, key);
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 4) {
        std::puts("usage: mod_harness <asi> <workdir> <mode>");
        return 2;
    }
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    g_mode = argv[3];
    std::printf("---- mode %s\n", g_mode.c_str());
    build_image(g_mode == "badtable");
    // The two transaction type records, once each in the game's memory (copied from constants, so
    // the harness's own image holds the only other copy, which the search skips).
    static const uint64_t kRecords[8] = {0, 0xC023ull, 0xC2C570759322BA5Bull, 0x00000C0710865695ull,
                                         0, 0x101ull, 0xB28E5FA5CA551F78ull, 0x00000B122CCB9152ull};
    uint8_t* rec = heap(0x1000);
    if (g_mode != "notypes") {
        std::memcpy(rec + 0x100, kRecords, 32);
        std::memcpy(rec + 0x300, kRecords + 4, 32);
    }
    g_type_records = reinterpret_cast<uint64_t>(rec);

    const fs::path work = argv[2];
    fs::remove_all(work);
    fs::create_directories(work / "bin" / "plugins");
    const fs::path asi = work / "bin" / "plugins" / "virtual-garages.asi";
    fs::copy_file(argv[1], asi);
    if (g_mode == "off" || g_mode == "ownedoff")
        std::ofstream(work / "bin" / "plugins" / "virtual-garages.ini") << "[virtual_garages]\nenabled = false\n";
    if (g_mode == "ownedoff")
        std::ofstream(work / "bin" / "plugins" / "virtual-garages-bought.txt") << "garage5 = 5\n";
    if (g_mode == "shrink") { // a storage unit bought with 3 (and this save owns it), the ini now asks for 1
        std::ofstream(work / "bin" / "plugins" / "virtual-garages.ini") << "[garage4]\nspots = 1\n";
        std::ofstream(work / "bin" / "plugins" / "virtual-garages-bought.txt") << "garage4 = 3\n";
        g_owned[kOurItem + 3] = 1;
    }
    if (g_mode == "lost" || g_mode == "ownedearly") // bought earlier; lost: this save doesn't own it
        std::ofstream(work / "bin" / "plugins" / "virtual-garages-bought.txt") << "garage3 = 3\n";
    if (g_mode == "ownedearly")
        g_owned[kOurItem + 2] = 1;
    // earlybuild, buildrace: the game hasn't made its item, price and award tables yet
    const uint32_t holders[3] = {0xABB75A0, 0xABB9AA8, 0xABB81F8};
    uint64_t held[3] = {};
    if (g_mode == "earlybuild" || g_mode == "buildrace" || g_mode == "ownedearly")
        for (int i = 0; i < 3; ++i) {
            held[i] = peek<uint64_t>(g_image + holders[i]);
            poke<uint64_t>(g_image + holders[i], 0);
        }
    auto make_tables = [&] {
        for (int i = 0; i < 3; ++i)
            poke<uint64_t>(g_image + holders[i], held[i]);
    };
    uint8_t* hidden = nullptr; // transient: the template item is not there yet while the game loads
    if (g_mode == "transient") {
        hidden = row_of(reinterpret_cast<uint8_t*>(peek<uint64_t>(g_items_obj + 0x58)), 27114, 0x68, kTplItem);
        poke<uint32_t>(hidden, kTplItem - 1);
    }
    if (g_mode == "shopoff")
        std::ofstream(work / "bin" / "plugins" / "virtual-garages.ini") << "[virtual_garages]\nshop = false\n";
    const fs::path logf = work / "logs" / "virtual-garages.txt";

    HMODULE mod = LoadLibraryW(asi.c_str());
    check(mod != nullptr, "module loads");
    if (!mod)
        return 1;
    check(patch_tick_count(mod), "the plugin's clock can be driven by the test");
    if (g_mode == "latebuild")
        g_hooks_open = false;
    using Init = vise_status_t(VISE_CALL*)(const vise_host_api_v1*, vise_plugin_info_v1*);
    using Shutdown = void(VISE_CALL*)(const vise_host_api_v1*);
    auto init = reinterpret_cast<Init>(GetProcAddress(mod, "vise_plugin_init"));
    auto shutdown = reinterpret_cast<Shutdown>(GetProcAddress(mod, "vise_plugin_shutdown"));
    vise_host_api_v1 host{};
    host.size = sizeof(host);
    host.abi_major = VISE_ABI_MAJOR;
    host.abi_minor = VISE_ABI_MINOR;
    host.log = &host_log;
    host.register_tick = &host_register_tick;
    host.unregister_tick = &host_unregister_tick;
    host.query_capability = &host_query;
    host.invoke_native = &host_invoke;
    host.register_hook = &host_register_hook;
    host.unregister_hook = &host_unregister_hook;
    host.target_image = &host_target_image;
    host.subscribe_event = &host_subscribe;
    host.unsubscribe_event = &host_unsubscribe;
    host.emit_event = &host_emit;
    vise_plugin_info_v1 info{};
    info.size = sizeof(info);
    check(init(&host, &info) == VISE_OK, "init returns ok");
    auto end = [&] {
        shutdown(&host);
        std::printf("%d failure(s)\n", g_failures);
        return g_failures ? 1 : 0;
    };

    // Whether the game's property list lists garage k, and counts it as owned.
    auto list_has = [](uint32_t item, bool* counted) {
        const auto* list = reinterpret_cast<const uint8_t*>(peek<uint64_t>(g_image + 0x7BD5A40));
        const int n = peek<uint16_t>(g_image + 0x7BD5A48);
        for (int i = 0; i < n; ++i)
            if (peek<uint32_t>(list + size_t(i) * 0x40) == item) {
                if (counted)
                    *counted = peek<uint32_t>(list + size_t(i) * 0x40 + 8) == 2;
                return true;
            }
        return false;
    };
    if (g_mode == "earlybuild" || g_mode == "ownedearly") {
        // The hooks are in, but the game reads the save before it has made its item tables (as seen in
        // game): our places go in anyway, as ViceGarage does, and our rows follow.
        const bool own = g_mode == "ownedearly";
        no_tick(3);
        check(detours_size() == 5, g_mode + ": hooks in during loading");
        game_build();
        check(peek<uint16_t>(g_image + 0x7BD5BF0) == 33, g_mode + ": our places are in at the first save read, before our rows");
        check(has(read_file(logf), "save read 1") && has(read_file(logf), "our places in; our rows follow (items: the game has not made the table yet"),
              g_mode + ": the save read and why our rows follow are logged");
        bool counted = false;
        check(list_has(kOurItem + 2, &counted) && list_has(kOurItem + 5, nullptr), g_mode + ": the game lists our garages");
        check(counted == own, own ? "ownedearly: the save's storage unit is counted as owned (its spots add up)"
                                  : "earlybuild: not counted, not owned");
        make_tables();
        no_tick(3);
        check(has(read_file(logf), "items: our 6 rows in") && has(read_file(logf), "awards: our 6 rows in"),
              g_mode + ": our rows go in once the game made its tables");
        tick(15);
        const std::string r = call(1, "vg.list");
        check(has(r, "\"ready\":true") && !has(r, "Load your save"), g_mode + ": ready, no save load needed");
        check(has(r, own ? "\"own_spots\":3," : "\"own_spots\":0,"), g_mode + ": owned spots right");
        check(!has(read_file(logf), "NEEDS A SAVE LOAD") && !has(read_file(logf), "MISSING") && g_subtitles == 0,
              g_mode + ": no warning");
        if (own)
            check(has(read_file(logf), "Port Gellhorn Storage Unit: owned"), "ownedearly: the storage unit is owned");
        const std::string b = call(2, "vg.buy", "[0]");
        check(has(b, "\"ok\":true") && has(b, "\"started\":true"), g_mode + ": buying the lock-up starts");
        tick(3);
        check(g_bank == 1'000'000 - 75'000 && g_owned.count(kOurItem), g_mode + ": charged once and granted");
        check(has(call(3, "vg.list"), "\"own_spots\":" + std::to_string(own ? 5 : 2) + ","), g_mode + ": its spots count");
        // a later save read from the pause menu: still in
        game_free();
        game_build();
        check(peek<uint16_t>(g_image + 0x7BD5BF0) == 33 && g_freed_ours == 0, g_mode + ": a second save read: in, and the game freed only its own");
        check(list_has(kOurItem, &counted) && counted, g_mode + ": the bought lock-up is counted after the save read");
        return end();
    }
    if (g_mode == "buildrace") {
        // The tables are made a moment before the save read, before the keeper's next look: the build hook
        // puts our rows in itself.
        no_tick(3);
        check(detours_size() == 5, "buildrace: hooks in during loading");
        make_tables();
        game_build();
        check(peek<uint16_t>(g_image + 0x7BD5BF0) == 33, "buildrace: our places are in at the first save read");
        check(has(read_file(logf), "save read 1") && has(read_file(logf), "our places in"), "buildrace: logged");
        int n = 0;
        table_row(g_items_obj, 0x58, 0x60, 0x68, kOurItem, &n);
        check(n == 27114 + 6, "buildrace: items +6, once");
        tick(15);
        check(has(call(1, "vg.list"), "\"ready\":true"), "buildrace: ready");
        check(g_subtitles == 0, "buildrace: no warning");
        return end();
    }

    int n = 0;
    if (g_mode == "off" || g_mode == "ownedoff") {
        Sleep(300);
        check(detours_size() == 0 && g_register_calls == 0, "off: no hooks");
        table_row(g_items_obj, 0x58, 0x60, 0x68, kOurItem, &n);
        check(n == 27114, "off: items table untouched");
        check(g_tick && !g_on_event, "off: a tick only for the owner's warning, no phone");
        check(has(read_file(logf), "start: OFF"), "off: says so in its log");
        tick(2);
        if (g_mode == "off")
            check(g_subtitles == 0, "off, owns none: no warning");
        else
            check(g_subtitles == 1 && has(read_file(logf), "NOT ACTIVE while you own"),
                  "ownedoff: owns one (bought file): warned within 2 s of being in the world");
        shutdown(&host);
        std::printf("%d failure(s)\n", g_failures);
        return g_failures ? 1 : 0;
    }

    // ---- the rows go in from game start, before any save is read
    if (g_mode == "transient") {
        Sleep(3000);
        std::string t0 = read_file(logf);
        check(!has(t0, "items: our 6 rows in") && !has(t0, "left alone"), "transient: no template yet: no rows, not latched as bad");
        game_build(); // a save read now: our places go in first (as ViceGarage does), our items follow
        check(peek<uint16_t>(g_image + 0x7BD5BF0) == 33, "transient: our places in at the save read, before our items");
        poke<uint32_t>(hidden, kTplItem); // the game finished loading
        check(wait_for(logf, "items: our 6 rows in"), "transient: our items follow once the template is there");
    }
    const bool bad = g_mode == "badtable";
    check(wait_for(logf, ": our 6 rows in", bad ? 2 : 3), bad ? "badtable: price bundles and awards still go in" : "items, price bundles and awards: our rows in from game start");
    std::string text = read_file(logf);
    if (g_mode == "transient")
        check(!has(text, "left alone"), "transient: once loaded, the rows go in and nothing is latched");
    if (g_mode == "badtable") {
        check(!has(text, "items: our 6 rows in"), "badtable: an items table of another size is left alone");
        Sleep(1500);
        check(count(read_file(logf), "27115 rows, not the 27114") == 1, "badtable: the wrong size is logged once, nothing copied");
        tick(2);
        game_build();
        const std::string r = call(1, "vg.list");
        check(has(r, "\"ready\":false"), "badtable: the app says not ready");
        const std::string b = call(2, "vg.buy", "[0]");
        check(has(b, "\"ok\":false") && g_applies == 0 && g_bank == 1'000'000, "badtable: nothing sold, nothing charged");
        tick(65);
        check(g_subtitles == 1, "badtable: one warning on screen after a minute in the world");
        shutdown(&host);
        std::printf("%d failure(s)\n", g_failures);
        return g_failures ? 1 : 0;
    }
    uint8_t* our_item = table_row(g_items_obj, 0x58, 0x60, 0x68, kOurItem + 5, &n);
    check(n == 27120 && our_item, "items: 27114 + 6, ours found by binary-searchable order");
    {
        auto* rows = reinterpret_cast<uint8_t*>(peek<uint64_t>(g_items_obj + 0x58));
        check(vg::find(rows, n, 0x68, kTplItem, 0xFFFFFFFF).sorted, "items: still sorted");
    }
    check(our_item && peek<uint64_t>(our_item + 8) == reinterpret_cast<uint64_t>(g_slot_layout), "our item uses the shared slot layout");
    check(peek<uint16_t>(g_slot_layout + 0x20) == 5, "the slot layout has 5 car slots now (v0..v4)");
    {
        const auto* s = reinterpret_cast<const vg::Slot*>(peek<uint64_t>(g_slot_layout + 0x18));
        bool ok = true;
        for (int i = 0; i < 5; ++i)
            ok &= vg::spot_number(s[i].name) >= 0 && s[i].one == 1 && (!i || s[i].name > s[i - 1].name);
        check(ok, "slots sorted, game slot names");
    }
    uint8_t* pr = table_row(g_prices_obj, 0x18, 0x20, 0x40, kSlotItem, &n);
    check(n == 26696 + 6 && pr, "price bundles: +6");
    check(pr && peek<uint32_t>(reinterpret_cast<uint8_t*>(peek<uint64_t>(pr + 0x20)) + 0x10) == 5, "the slot item's price entry lists 5 slots");
    uint8_t* aw = table_row(g_awards_obj, 0x18, 0x20, 0x70, kOurAward + 3, &n);
    check(n == 2388 + 6 && aw, "awards: +6");
    check(aw && peek<uint32_t>(reinterpret_cast<uint8_t*>(peek<uint64_t>(aw + 0x18))) == kOurItem + 3, "our award hands out our item");
    check(peek<uint32_t>(g_award_list) == kTplItem, "the template award still hands out its own");

    // ---- hooks
    if (g_mode == "stuck") {
        // VISE can't patch at all, and every try blocks 650 ms: 4 simulated minutes of ticks
        tick(240.0);
        check(detours_size() == 0, "stuck: no hooks");
        check(g_register_calls <= 3 && g_register_seconds < 2.0,
              "stuck: at most 3 tries, under 2 s blocked in 4 minutes (" + std::to_string(g_register_calls) + " tries)");
        check(has(read_file(logf), "gave up after") && has(read_file(logf), "NOT ACTIVE this session"), "stuck: gives up and says so");
        game_build();
        check(peek<uint16_t>(g_image + 0x7BD5BF0) == 27, "stuck: no places of ours without the hooks");
        tick(2);
        check(has(call(1, "vg.list"), "could not start"), "stuck: the app says it could not start");
        check(g_subtitles == 1, "stuck: one warning on screen");
        const int calls_then = g_register_calls;
        tick(120);
        check(g_register_calls == calls_then, "stuck: no tries after giving up");
        shutdown(&host);
        std::printf("%d failure(s)\n", g_failures);
        return g_failures ? 1 : 0;
    }
    if (g_mode == "latebuild") {
        // VISE stays busy through the loading screen; the save is read without our build hook.
        no_tick(3);
        check(detours_size() == 0, "latebuild: no hooks yet");
        game_build();
        check(peek<uint16_t>(g_image + 0x7BD5BF0) == 27, "latebuild: the first save read has none of our places");
        g_hooks_open = true; // VISE frees up while the player is already in the world
        tick(45);
        check(detours_size() == 5, "latebuild: the hooks go in later, in the world");
        const std::string r = call(1, "vg.list");
        check(has(r, "\"ready\":false") && has(r, "Load your save once"), "latebuild: the app says to load the save once, not 'getting ready'");
        check(has(call(2, "vg.buy", "[0]"), "\"ok\":false") && g_applies == 0 && g_bank == 1'000'000, "latebuild: nothing sold, nothing charged");
        check(g_subtitles == 1 && has(read_file(logf), "NEEDS A SAVE LOAD"), "latebuild: one message on screen, and the log says why");
        // The player loads the save from the pause menu: the game frees and rebuilds, now through our hooks.
        game_free();
        no_tick(4);
        game_build();
        check(peek<uint16_t>(g_image + 0x7BD5BF0) == 33, "latebuild: after loading the save our places are in");
        tick(15);
        const std::string r2 = call(3, "vg.list");
        check(has(r2, "\"ready\":true") && !has(r2, "Load your save"), "latebuild: ready after the save load");
        check(has(call(4, "vg.buy", "[0]"), "\"ok\":true"), "latebuild: buying works after the save load");
        tick(3);
        check(g_bank == 1'000'000 - 75'000 && g_owned.count(kOurItem), "latebuild: charged and granted");
        check(g_subtitles == 1, "latebuild: no further warnings");
        shutdown(&host);
        std::printf("%d failure(s)\n", g_failures);
        return g_failures ? 1 : 0;
    }
    if (g_mode == "notick") {
        // Menus and the loading screen: no script tick at all, and VISE answers busy three times.
        no_tick(40);
        check(detours_size() == 5, "notick: all 5 hooks in during the loading screen, with no game tick");
        check(has(read_file(logf), "hooks placed: 5 of 5"), "notick: logged");
    }
    tick(g_mode == "busy" ? 20.0 : g_mode == "slowok" ? 10.0 : 2.0);
    if (g_mode == "slowok")
        check(detours_size() == 5 && !has(read_file(logf), "gave up"), "slowok: 150 ms per hook: all 5 placed within 10 s, no give-up");
    if (g_mode == "busy")
        check(detours_size() == 5 && g_register_calls > 3, "busy: hooks placed after busy answers");
    else if (g_mode == "refused")
        check(!detours_has(0x1EC5750), "refused: no build hook without the others");
    else
        check(detours_size() == 5, "5 hooks placed at start");

    // ---- the save is read: the game builds its property list
    game_build();
    int np = peek<uint16_t>(g_image + 0x7BD5BF0);
    uint16_t listed = peek<uint16_t>(g_image + 0x7BD5A48);
    if (g_mode == "refused") {
        check(np == 27 && listed == 27, "refused: no places of ours");
        tick(3);
        check(has(call(1, "vg.list"), "\"ready\":false"), "refused: not ready");
        check(has(call(2, "vg.buy", "[0]"), "\"ok\":false") && g_bank == 1'000'000, "refused: nothing sold");
        tick(62);
        check(g_subtitles == 1, "refused: one warning on screen");
        shutdown(&host);
        std::printf("%d failure(s)\n", g_failures);
        return g_failures ? 1 : 0;
    }
    check(np == 33 && listed == 33, "places: 27 + 6, all in the property list");
    auto* places = reinterpret_cast<uint8_t*>(peek<uint64_t>(g_image + 0x7BD5BE8));
    check(vg::find(places, np, 0x90, kTplPlace, 0xFFFFFFFF).sorted, "places: still sorted");
    const int spots_want[6] = {2, 2, 3, 3, 5, 5}; // shrink: the ini's 1 is kept at the 3 it was bought with
    if (g_mode == "shrink")
        check(has(read_file(logf), "the ini asks for 1 spots, but it was bought with 3: keeping 3"), "shrink: the clamp is logged");
    bool spots_ok = true, far_ok = true, zone_ok = true, item_ok = true;
    for (int k = 0; k < 6; ++k) {
        uint8_t* row = row_of(places, np, 0x90, kOurPlace + k);
        if (!row) {
            spots_ok = false;
            continue;
        }
        item_ok &= peek<uint32_t>(row + 8) == kOurItem + static_cast<uint32_t>(k);
        const auto* pts = reinterpret_cast<const uint8_t*>(peek<uint64_t>(row + 0x58));
        const int c = peek<uint16_t>(row + 0x60);
        int spots = 0;
        for (int i = 0; i < c; ++i) {
            const uint8_t* p = pts + size_t(i) * 0x40;
            if (vg::spot_number(peek<uint32_t>(p)) >= 0) {
                ++spots;
                far_ok &= peek<float>(p + 0x10) < -11000.0f && peek<float>(p + 0x14) < -11000.0f;
            }
        }
        spots_ok &= spots == spots_want[k];
        const auto* z = reinterpret_cast<const uint8_t*>(peek<uint64_t>(row + 0x48));
        zone_ok &= peek<uint32_t>(z) == kZone && z != g_tpl_zone;
    }
    check(item_ok, "each of our places names its own item");
    check(spots_ok, "parking spots per garage: 2 2 3 3 5 5");
    check(far_ok, "every virtual spot is far outside the map");
    check(zone_ok, "our places keep the template's area, in memory of their own");
    check(peek<uint16_t>(row_of(places, np, 0x90, kTplPlace) + 0x60) == 7, "the template place is unchanged");
    if (g_mode == "lost") {
        tick(12);
        check(has(read_file(logf), "MISSING: Port Gellhorn Storage Unit was bought earlier"), "lost: logged");
        check(g_subtitles == 1, "lost: one message on screen");
        tick(5);
        check(g_subtitles == 1 && count(read_file(logf), "MISSING:") == 1, "lost: only once");
        return end();
    }

    // ---- a save read again: the game frees its places, and must only ever free its own
    tick(2);
    game_free();
    check(g_frees == 1 && g_freed_ours == 0, "the game frees only its own places table");
    game_build();
    np = peek<uint16_t>(g_image + 0x7BD5BF0);
    check(np == 33, "after a second save read our places are back (from the fresh template)");
    // and on the way out
    if (detours_has(0x2ABFE80))
        reinterpret_cast<Fn4*>(detour_at(0x2ABFE80))(nullptr, nullptr, nullptr, nullptr);
    check(g_frees == 2 && g_freed_ours == 0, "exit: the game frees only its own places");
    game_build();

    // ---- area events: ours are dropped, the game's pass
    auto enter = reinterpret_cast<Moved*>(detour_at(0x2B04760));
    auto leave = reinterpret_cast<Moved*>(detour_at(0x2B05CB0));
    enter(kTplPlace, 1, 2, 3);
    check(g_enters == 1 && g_last_enter == kTplPlace, "entering a game garage passes through");
    enter(kOurPlace + 2, 1, 2, 3);
    leave(kOurPlace + 2, 1, 2, 3);
    check(g_enters == 1, "entering or leaving one of ours is dropped");
    leave(kTplPlace, 1, 2, 3);
    check(g_enters == 2, "leaving a game garage passes through");

    tick(1.5);
    {
        const std::string t1 = read_file(logf);
        check(has(t1, "WARN area events for our garages dropped: 2") && has(t1, "game garage(s) 05ED16A9"),
              "dropped area events: a loud WARN naming the game garage that shares the area");
    }

    // ---- in the world: the type records are found, the app lists the garages
    tick(6);
    if (g_mode == "notypes") {
        check(wait_for(logf, "found 0 and 0 time(s)"), "notypes: the search finds nothing");
        tick(1);
        const std::string l = call(1, "vg.list");
        check(has(l, "\"ready\":false") && has(l, "Buying is unavailable"), "notypes: the app says buying is unavailable");
        check(has(call(2, "vg.buy", "[0]"), "\"ok\":false") && g_bank == 1'000'000 && g_applies == 0, "notypes: nothing charged");
        tick(65);
        check(g_subtitles == 0, "notypes: no alarming warning (owned garages still work)");
        check(has(read_file(logf), "buying unavailable"), "notypes: logged");
        shutdown(&host);
        std::printf("%d failure(s)\n", g_failures);
        return g_failures ? 1 : 0;
    }
    check(wait_for(logf, "found 1 and 1 time(s)"), "transaction type records found exactly once each");
    tick(1);
    std::string r = call(1, "vg.list");
    check(has(r, "\"id\":1,\"ok\":true"), "vg.list answers");
    check(has(r, "\"ready\":true"), "ready once in the world");
    check(has(r, "\"bank\":1000000"), "the list shows the bank");
    check(has(r, "\"name\":\"Vice Port Warehouse\",\"spots\":5,\"price\":450000,\"owned\":false"), "the warehouse is listed");
    if (g_mode == "shrink")
        check(has(r, "\"own_spots\":3,\"all_spots\":20"), "shrink: 3 of 20 spots owned (the storage unit bought earlier)");
    else
        check(has(r, "\"own_spots\":0,\"all_spots\":20"), "0 of 20 spots owned");

    if (g_mode == "shopoff") {
        check(has(r, "\"shop\":false"), "shopoff: the app knows");
        r = call(2, "vg.buy", "[0]");
        check(has(r, "\"ok\":false") && has(r, "Sales are off") && g_bank == 1'000'000 && g_applies == 0, "shopoff: nothing sold");
        shutdown(&host);
        std::printf("%d failure(s)\n", g_failures);
        return g_failures ? 1 : 0;
    }

    // ---- right after a load, nothing is sold: the inventory may not say yet what the player owns
    r = call(50, "vg.buy", "[0]");
    check(has(r, "\"ok\":false") && has(r, "just loaded") && g_applies == 0 && g_bank == 1'000'000, "just after a load: buying waits");
    tick(4);

    // ---- buying
    g_bank = 400'000;
    r = call(2, "vg.buy", "[4]");
    check(has(r, "\"ok\":false") && has(r, "Not enough money"), "too poor for the warehouse: refused");
    check(g_bank == 400'000 && g_applies == 0, "refused: nothing charged, nothing sent");
    r = call(3, "vg.buy", "[9]");
    check(has(r, "\"ok\":false"), "a garage that doesn't exist: refused");
    if (g_mode == "batchfail" || g_mode == "batchnone") {
        r = call(4, "vg.buy", "[0]");
        check(has(r, "\"ok\":false") && has(r, "refunded"), g_mode + ": the app says it's being refunded");
        tick(3);
        check(g_bank == 400'000 && g_applies == 0, g_mode + ": refunded at once, nothing applied");
        check(has(read_file(logf), g_mode == "batchfail" ? "the transaction call failed (batch: status" : "gave no batch (batch: status 0, 1 returned, 0xFFFFFFFF (-1))"),
              g_mode + ": VISE's status and the return are logged");
        return end();
    }
    r = call(4, "vg.buy", "[0]");
    check(has(r, "\"ok\":true") && has(r, "\"started\":true"), "the lock-up: purchase starts");
    {
        const std::string t = read_file(logf);
        check(has(t, "award 0x564747A0") && has(t, "; batch: status 0, 1 returned, 0x") && has(t, "; apply: status 0"),
              "the purchase log has the award, every call's status and return");
        if (g_mode == "batchzero")
            check(has(t, "batch: status 0, 1 returned, 0x0 (0)"), "batchzero: a batch of 0 is logged and the purchase goes on");
    }
    check(g_bank == 325'000, "the bank is charged $75,000");
    check(g_request_award == kOurAward && g_request_type == reinterpret_cast<uint64_t>(rec + 0x100) &&
              g_info_type == reinterpret_cast<uint64_t>(rec + 0x300),
          "the transaction names our award and the type records");
    r = call(5, "vg.buy", "[1]");
    const bool grants = g_mode == "normal" || g_mode == "busy" || g_mode == "shrink" || g_mode == "transient" || g_mode == "slowok" ||
                       g_mode == "notick" || g_mode == "batchzero";
    check(grants ? has(r, "\"ok\":true") || has(r, "Another purchase") : has(r, "Another purchase"),
          "a second purchase while one is going through waits");
    if (grants) {
        tick(1.5);
        r = call(6, "vg.list");
        check(has(r, "\"name\":\"Little Havana Lock-Up\",\"spots\":2,\"price\":75000,\"owned\":true"), "normal: the lock-up is owned");
        check(has(r, "is yours: +2 spots"), "normal: the app says so");
        r = call(7, "vg.buy", "[0]");
        check(has(r, "already own"), "normal: can't buy it twice");
        check(g_bank <= 325'000, "normal: bank after one or two purchases");
        game_build();
        text = read_file(logf);
        tick(2);
        text = read_file(logf);
        check(has(text, "counted as owned"), "normal: the log reports the property list");
        const auto* list = g_list_rows;
        bool counted = false;
        for (int i = 0; i < 33; ++i)
            counted |= peek<uint32_t>(list + size_t(i) * 0x40) == kOurItem && peek<uint32_t>(list + size_t(i) * 0x40 + 8) == 2;
        check(counted, "normal: the game's list counts our lock-up (its spots add to the capacity)");
        check(has(read_file(work / "bin" / "plugins" / "virtual-garages-bought.txt"), "garage1 = 2"),
              "normal: the spots it was bought with are written down");
    } else if (g_mode == "loadmid") {
        // a save is loaded 5 s into the purchase (with its own bank): dropped, no refund into a save that never paid
        tick(5);
        g_bank = 500'000;
        game_free();
        game_build();
        tick(30);
        check(g_bank == 500'000, "loadmid: no refund after a real load (the loaded save has its own bank)");
        check(has(read_file(logf), "LOAD during a purchase (garage 1): dropped, no money moved"), "loadmid: logged loudly");
        r = call(6, "vg.list");
        check(has(r, "\"buying\":-1") && !has(r, "refunded"), "loadmid: the app shows nothing in flight");
        // another ped (a reload or a character switch) is a load too
        tick(12);
        g_ped = 0x77;
        tick(1.5);
        check(has(call(7, "vg.buy", "[1]"), "just loaded"), "loadmid: another ped: buying waits again");
        tick(11);
        check(has(call(8, "vg.buy", "[1]"), "\"ok\":true"), "loadmid: 10 s later it is sold");
    } else if (g_mode == "loadrace") {
        // Negan's race: the deadline runs out in the same second as a load of a save that owns the garage
        tick(19.6);
        g_bank = 500'000;
        g_owned[kOurItem] = 1;
        game_free();
        game_build();
        tick(15);
        check(g_bank == 500'000, "loadrace: deadline and load in the same second: no refund, no charge into the loaded save");
        check(has(read_file(logf), "dropped, no money moved"), "loadrace: dropped");
        // Negan's repro: refunded, then a save that already owns that garage is loaded
        r = call(6, "vg.buy", "[2]");
        check(has(r, "\"ok\":true") && g_bank == 340'000, "loadrace: the storage unit charged");
        tick(21);
        check(g_bank == 500'000, "loadrace: not handed over, refunded");
        g_bank = 600'000;
        g_owned[kOurItem + 2] = 1;
        game_free();
        game_build();
        tick(15);
        check(g_bank == 600'000, "loadrace: a loaded save that owns the refunded garage is not charged");
    } else if (g_mode == "falseload") {
        // the places-free signal without a real load: the bank is unchanged, so the purchase carries on
        tick(5);
        game_free();
        game_build();
        tick(25);
        check(g_bank == 400'000, "falseload: the never-arriving award is still refunded after a false load");
        check(has(read_file(logf), "parked purchase carries on"), "falseload: logged as no real load");
        game_free(); // another false load while watching for a late arrival...
        game_build();
        g_owned[kOurItem] = 1; // ...and the award arrives
        tick(15);
        check(g_bank == 325'000, "falseload: the late award is charged again, once");
        tick(5);
        check(g_bank == 325'000, "falseload: only once");
    } else if (g_mode == "chargefail") {
        tick(21);
        check(g_bank == 400'000, "chargefail: first attempt refunded");
        g_charge_broken = true;
        r = call(6, "vg.buy", "[0]");
        check(has(r, "\"ok\":false") && has(r, "refused the payment") && g_bank == 400'000, "chargefail: the second charge is refused");
        g_charge_broken = false;
        g_owned[kOurItem] = 1; // the first award arrives late after all
        tick(2);
        check(g_bank == 325'000, "chargefail: the refused charge kept the old state: the late award is charged");
    } else if (g_mode == "refundfail") {
        // the refund is refused for a while: asked again, and only then called refunded
        g_cash_broken = true;
        tick(23);
        check(g_bank == 325'000, "refundfail: no money back while the bank refuses");
        r = call(6, "vg.list");
        check(has(r, "Refunding your $75000") && !has(r, "was refunded"), "refundfail: the app says refunding, not refunded");
        check(has(r, "\"buying\":0"), "refundfail: still in flight, no other purchase meanwhile");
        g_cash_broken = false;
        tick(2);
        check(g_bank == 400'000, "refundfail: refunded once the bank takes it");
        check(has(call(7, "vg.list"), "was refunded"), "refundfail: now it says refunded");
        tick(5);
        check(g_bank == 400'000, "refundfail: refunded exactly once");
    } else if (g_mode == "retry") {
        // Negan's double charge: times out, refunded, bought again with success, never charged a third time
        tick(21);
        check(g_bank == 400'000, "retry: first attempt refunded");
        r = call(6, "vg.buy", "[0]");
        check(has(r, "\"ok\":true"), "retry: second attempt starts");
        tick(2);
        check(has(call(7, "vg.list"), "\"name\":\"Little Havana Lock-Up\",\"spots\":2,\"price\":75000,\"owned\":true"), "retry: owned");
        tick(10);
        check(g_bank == 325'000, "retry: paid exactly once in total");
    } else {
        // never / late: not owned after 20 s, refunded
        tick(21);
        check(g_bank == 400'000, g_mode + ": refunded after 20 s");
        r = call(6, "vg.list");
        check(has(r, "was refunded"), g_mode + ": the app says it was refunded");
        check(has(r, "\"name\":\"Little Havana Lock-Up\",\"spots\":2,\"price\":75000,\"owned\":false"), g_mode + ": not owned");
        if (g_mode == "late") {
            g_owned[kOurItem] = 1; // the game hands it over after all
            tick(2);
            check(g_bank == 325'000, "late: charged again when it arrives after the refund");
            tick(3);
            check(g_bank == 325'000, "late: charged only once more");
        }
    }

    // ---- unknown calls and other apps are ignored or answered
    g_replies.clear();
    const std::string other = R"({"id":40,"app":"sunshine","fn":"vg.list","args":[]})";
    g_on_event(nullptr, {"phone_kit.call", 14}, {other.data(), other.size()});
    tick(0.3);
    check(g_replies.empty(), "calls for another app are left alone");
    r = call(41, "vg.nope");
    check(has(r, "\"ok\":false"), "an unknown call gets an error, not silence");

    shutdown(&host);
    text = read_file(logf);
    check(has(text, "shutdown"), "shutdown written");
    check(g_subtitles == 0, "no warning when all is well");
    std::printf("%d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
