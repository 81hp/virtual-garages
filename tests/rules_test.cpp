// Tests for rules.cpp: no game needed. Run: rules_test.exe (exit code 0 = all passed).
#include "rules.hpp"

#include <algorithm>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

static int failed = 0, passed = 0;
#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (cond)                                                                                                      \
            ++passed;                                                                                                  \
        else {                                                                                                         \
            ++failed;                                                                                                  \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);                                                \
        }                                                                                                              \
    } while (0)

static uint32_t u32(const uint8_t* p)
{
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}
static float f32(const uint8_t* p)
{
    float v;
    std::memcpy(&v, p, 4);
    return v;
}

static void ini()
{
    const auto d = vg::default_config();
    CHECK(d.enabled && d.shop);
    int spots = 0;
    int64_t price = 0;
    for (const auto& g : d.garages)
        spots += g.spots, price += g.price;
    CHECK(spots == 20);
    CHECK(price == 1'370'000);
    CHECK(d.garages[0].spots == 2 && d.garages[0].price == 75000);
    CHECK(d.garages[2].spots == 3 && d.garages[2].price == 160000);
    CHECK(d.garages[5].spots == 5 && d.garages[5].price == 450000);
    CHECK(vg::layout_slots(d) == 5);

    // empty and garbage: the defaults
    CHECK(vg::parse_ini("").garages[4].price == 450000);
    CHECK(vg::parse_ini("\x01\x02 nonsense ===\n[[[").garages[1].name == "Washington Beach Lock-Up");

    const auto c = vg::parse_ini("; comment\r\n[virtual_garages]\r\nenabled = TRUE\r\nshop=off\r\n"
                                 "[garage1]\r\nname = Home Base ; my name\r\nspots = 4\r\nprice = $1,000,000\r\n"
                                 "[GARAGE6]\nspots=99\nprice=-5\n[garage7]\nspots=1\n[garage3]\nspots = abc\nprice=12x\n");
    CHECK(c.enabled && !c.shop);
    CHECK(c.garages[0].name == "Home Base");
    CHECK(c.garages[0].spots == 4);
    CHECK(c.garages[0].price == 1'000'000);
    CHECK(c.garages[5].spots == vg::kMaxSpots); // clamped
    CHECK(c.garages[5].price == 0);
    CHECK(c.garages[2].spots == 3 && c.garages[2].price == 160000); // bad values keep the default
    CHECK(vg::layout_slots(c) == vg::kMaxSpots);
    CHECK(vg::parse_ini("[virtual_garages]\nenabled=false").enabled == false);
    CHECK(vg::parse_ini("[virtual_garages]\nenabled=maybe").enabled == true);
    CHECK(vg::parse_ini("[garage2]\nspots=0").garages[1].spots == 1);
    CHECK(vg::parse_ini("[garage2]\nprice=5000000000").garages[1].price == 999'999'999);
    CHECK(vg::parse_ini("[garage2]\nname=").garages[1].name == "Washington Beach Lock-Up");
    // no newline at the end
    CHECK(vg::parse_ini("[garage4]\nprice=7").garages[3].price == 7);
}

static void hashes()
{
    CHECK(vg::joaat("") == 0);
    // Spot names: distinct for 0..19 and found back.
    for (int i = 0; i < 20; ++i) {
        CHECK(vg::spot_number(vg::spot_name(i)) == i);
        for (int j = 0; j < i; ++j)
            CHECK(vg::spot_name(i) != vg::spot_name(j));
    }
    CHECK(vg::spot_number(0x12345678) == -1);
    const uint8_t abc[] = {'a', 'b', 'c'};
    CHECK(vg::checksum(abc, 3) == 0xE71FA2190541574Bull); // FNV-1a 64 of "abc"
}

static void tables()
{
    constexpr uint32_t stride = 0x10;
    const uint32_t keys[] = {0x10, 0x20, 0x30, 0x72254FB4, 0x90000000};
    std::vector<uint8_t> rows((5 + 6) * stride, 0);
    for (int i = 0; i < 5; ++i) {
        std::memcpy(&rows[i * stride], &keys[i], 4);
        rows[i * stride + 4] = static_cast<uint8_t>(i);
    }
    auto p = vg::find(rows.data(), 5, stride, 0x72254FB4, 0x56474700);
    CHECK(p.sorted && !p.present && p.src == 3 && p.at == 3);
    int n = 5;
    for (uint32_t k = 0; k < 6; ++k) {
        uint8_t row[stride] = {};
        const uint32_t key = 0x56474700 + k;
        std::memcpy(row, &key, 4);
        vg::insert(rows.data(), n, stride, vg::find(rows.data(), n, stride, 0x72254FB4, key).at, row);
        ++n;
    }
    bool sorted = true;
    for (int i = 1; i < n; ++i)
        sorted &= u32(&rows[i * stride]) > u32(&rows[(i - 1) * stride]);
    CHECK(sorted);
    CHECK(n == 11);
    p = vg::find(rows.data(), n, stride, 0x72254FB4, 0x56474703);
    CHECK(p.present && p.src == 9);
    CHECK(rows[9 * stride + 4] == 3); // the template row moved along intact

    std::vector<uint8_t> bad(rows.begin(), rows.begin() + 3 * stride);
    std::swap_ranges(bad.begin(), bad.begin() + stride, bad.begin() + stride);
    CHECK(!vg::find(bad.data(), 3, stride, 1, 2).sorted);
    CHECK(vg::find(rows.data(), n, stride, 0x99, 0x99).src == -1);

    uint8_t blob[16];
    const uint32_t words[] = {0x72254FB4, 0xB6A273E0, 0x05ED16A9, 0x72254FB4};
    std::memcpy(blob, words, 16);
    const vg::Swap s[] = {{0x72254FB4, 0x56474702}, {0xB6A273E0, 0x564747A2}, {0x05ED16A9, 0x564747F2}};
    CHECK(vg::swap_keys(blob, 16, s, 3) == 4);
    CHECK(u32(blob) == 0x56474702 && u32(blob + 4) == 0x564747A2 && u32(blob + 8) == 0x564747F2 && u32(blob + 12) == 0x56474702);
}

static void put_point(uint8_t* p, uint32_t name, float x, float y, float z, float heading, uint32_t kind)
{
    std::memset(p, 0, vg::kPointSize);
    std::memcpy(p, &name, 4);
    std::memcpy(p + 0x10, &x, 4);
    std::memcpy(p + 0x14, &y, 4);
    std::memcpy(p + 0x18, &z, 4);
    std::memcpy(p + 0x1C, &x, 4);
    std::memcpy(p + 0x20, &heading, 4);
    std::memcpy(p + 0x24, &kind, 4);
}

static void points()
{
    // The template garage from the probe run: spots v0 and v1, three other points, two at the origin.
    uint8_t t[7 * vg::kPointSize];
    put_point(t + 0 * 0x40, 0x6AFFE656, 1665.0f, 450.0f, 2.5f, 0.0f, 1);
    put_point(t + 1 * 0x40, vg::spot_name(0), 1659.9f, 446.1f, 2.0f, 1.35f, 0x4A9327BF);
    put_point(t + 2 * 0x40, vg::spot_name(1), 1658.4f, 439.1f, 2.0f, 1.35f, 0x4A9327BF);
    put_point(t + 3 * 0x40, 0x98C52740, 1670.0f, 446.1f, 3.0f, 0.0f, 2);
    put_point(t + 4 * 0x40, 0xE1F3A794, 1650.0f, 440.0f, 2.0f, 0.0f, 3);
    put_point(t + 5 * 0x40, 0xBB01AB4B, 0.0f, 0.0f, 0.0f, 0.0f, 4);
    put_point(t + 6 * 0x40, 0xAD3E0FC4, 0.0f, 0.0f, 0.0f, 0.0f, 5);
    for (int spots : {2, 3, 5, 10}) {
        std::vector<uint8_t> out(size_t(vg::kMaxSpots + 7) * vg::kPointSize, 0xCC);
        const int m = vg::build_points(t, 7, 4, spots, out.data());
        CHECK(m == spots + 5);
        const vg::Vec lot = vg::virtual_lot(4);
        for (int s = 0; s < spots; ++s) {
            const uint8_t* p = &out[size_t(s) * 0x40];
            CHECK(u32(p) == vg::spot_name(s));
            CHECK(f32(p + 0x10) == lot.x + 8.0f * s && f32(p + 0x14) == lot.y && f32(p + 0x18) == lot.z);
            CHECK(f32(p + 0x1C) == f32(p + 0x10));
            CHECK(std::fabs(f32(p + 0x20) - 1.35f) < 1e-6f && u32(p + 0x24) == 0x4A9327BF);
        }
        const uint8_t* sign = &out[size_t(spots) * 0x40];
        CHECK(u32(sign) == 0x6AFFE656);
        CHECK(std::fabs(f32(sign + 0x10) - (lot.x + 5.1f)) < 0.01f && std::fabs(f32(sign + 0x14) - (lot.y + 3.9f)) < 0.01f);
        const uint8_t* origin = &out[size_t(spots + 3) * 0x40];
        CHECK(u32(origin) == 0xBB01AB4B && f32(origin + 0x10) == 0.0f && f32(origin + 0x14) == 0.0f);
    }
    // Far from every garage the game has (x -6840..1958, y -5706..4214) and from each other.
    for (int g = 0; g < vg::kGarages; ++g) {
        const vg::Vec v = vg::virtual_lot(g);
        CHECK(v.x < -6840.0f - 4000.0f && v.y < -5706.0f - 4000.0f);
        if (g)
            CHECK(vg::virtual_lot(g - 1).x - v.x >= 8.0f * vg::kMaxSpots);
    }
    uint8_t nospot[vg::kPointSize];
    put_point(nospot, 0x1234, 1, 2, 3, 0, 0);
    uint8_t out[(vg::kMaxSpots + 1) * vg::kPointSize];
    CHECK(vg::build_points(nospot, 1, 0, 2, out) == 0);
    CHECK(vg::build_points(t, 7, 0, 0, out) == 0);
    CHECK(vg::build_points(t, 7, 0, vg::kMaxSpots + 1, out) == 0);
}

static void slots()
{
    vg::Slot s[vg::kMaxSpots];
    CHECK(vg::make_slots(5, s) == 5);
    bool ok = true;
    for (int i = 0; i < 5; ++i) {
        ok &= s[i].one == 1 && s[i].any == 0xFFFFFFFFu && vg::spot_number(s[i].name) >= 0 && vg::spot_number(s[i].name) < 5;
        if (i)
            ok &= s[i].name > s[i - 1].name;
    }
    CHECK(ok);

    const uint32_t item = 0x87D55CDE;
    vg::PriceSlot have[2] = {{vg::spot_name(0) ^ item, vg::spot_name(0), 0, 1, {}}, {vg::spot_name(1) ^ item, vg::spot_name(1), 0, 1, {}}};
    if (have[1].hash < have[0].hash)
        std::swap(have[0], have[1]);
    have[0].rest[0] = 77; // kept as it was
    vg::PriceSlot out[vg::kMaxSpots + 4];
    const int m = vg::make_price_slots(have, 2, item, 5, out);
    CHECK(m == 5);
    bool sorted = true, kept = false;
    int seen = 0;
    for (int i = 0; i < m; ++i) {
        sorted &= !i || out[i].hash > out[i - 1].hash;
        kept |= out[i].rest[0] == 77;
        CHECK(out[i].hash == (out[i].name ^ item) && out[i].one == 1);
        seen |= 1 << vg::spot_number(out[i].name);
    }
    CHECK(sorted && kept && seen == 0x1F);
}

static void calls()
{
    auto c = vg::parse_call(R"({"id":7,"app":"garages","fn":"vg.buy","args":[2]})");
    CHECK(c && c->id == 7 && c->app == "garages" && c->fn == "vg.buy" && c->arg0 == 2);
    c = vg::parse_call(R"({ "args" : [ 4.0 ], "fn" : "vg.buy", "app" : "garages", "id" : 12.0 })");
    CHECK(c && c->id == 12 && c->arg0 == 4);
    c = vg::parse_call(R"({"id":3,"app":"garages","fn":"vg.list","args":{}})");
    CHECK(c && c->fn == "vg.list" && !c->arg0);
    c = vg::parse_call(R"({"id":3,"app":"garages","fn":"vg.list","args":[]})");
    CHECK(c && !c->arg0);
    c = vg::parse_call(R"({"id":3,"app":"garages","fn":"vg.list"})");
    CHECK(c && !c->arg0);
    c = vg::parse_call(R"({"id":3,"app":"sun\"shine","fn":"x"})");
    CHECK(c && c->app == "sun\"shine");
    CHECK(!vg::parse_call(""));
    CHECK(!vg::parse_call("{}"));
    CHECK(!vg::parse_call(R"({"id":"x","app":"garages","fn":"vg.list"})"));
    CHECK(!vg::parse_call(R"({"id":1,"app":"garages","fn":"vg.list)"));
    CHECK(!vg::parse_call(R"({"id":1e300,"app":"garages","fn":"vg.list"})"));
    c = vg::parse_call(R"({"id":1,"app":"garages","fn":"vg.buy","args":["2"]})");
    CHECK(c && !c->arg0);

    CHECK(vg::json_string("a\"b\\c\nd") == "\"a\\\"b\\\\c d\"");
    CHECK(vg::json_string("Vice Port Warehouse") == "\"Vice Port Warehouse\"");
}

static void buying()
{
    using B = vg::BuyBlock;
    CHECK(vg::can_buy(0, true, false, false, true, 75000, 75000) == B::none);
    CHECK(vg::can_buy(0, true, false, false, true, 74999, 75000) == B::too_poor);
    CHECK(vg::can_buy(0, true, false, false, true, -1, 75000) == B::no_bank);
    CHECK(vg::can_buy(0, true, false, true, true, 1'000'000, 75000) == B::owned);
    CHECK(vg::can_buy(0, true, true, false, true, 1'000'000, 75000) == B::busy);
    CHECK(vg::can_buy(0, false, false, false, true, 1'000'000, 75000) == B::not_ready);
    CHECK(vg::can_buy(0, true, false, false, false, 1'000'000, 75000) == B::shop_closed);
    CHECK(vg::can_buy(-1, true, false, false, true, 1'000'000, 75000) == B::unknown_garage);
    CHECK(vg::can_buy(6, true, false, false, true, 1'000'000, 75000) == B::unknown_garage);
    CHECK(vg::can_buy(5, true, false, false, true, 0, 0) == B::none); // a free one in the ini
    for (int b = 1; b <= 7; ++b)
        CHECK(std::strlen(vg::block_text(static_cast<B>(b))) > 5);
}

static void money()
{
    using S = vg::Stage;
    using K = vg::Step;
    // Negan's double charge: a buy times out and is refunded, the retry succeeds, and the old refund
    // must not charge again.
    {
        vg::Ledger l;
        int64_t bank = 100'000;
        bank -= 75'000;
        l.charged(0, 75'000, 0.0, 20.0, bank);
        CHECK(l.busy() && l.busy_garage() == 0 && l.expected_bank() == 25'000);
        CHECK(l.step(0, false, 5.0).kind == K::none);
        auto st = l.step(0, false, 20.0);
        CHECK(st.kind == K::refund && st.money == 75'000);
        bank += st.money;
        l.moved(0, true, 20.0, bank);
        CHECK(l.stage(0) == S::refunded && !l.busy() && l.open());
        bank -= 75'000; // the retry, charged
        l.charged(0, 75'000, 30.0, 20.0, bank);
        CHECK(l.step(0, true, 31.0).kind == K::done);
        for (double t = 32; t < 300; t += 1)
            CHECK(l.step(0, true, t).kind == K::none);
        CHECK(bank == 25'000); // paid exactly once
    }
    // A refund the bank refuses is asked again, and only then counts as refunded.
    {
        vg::Ledger l;
        l.charged(2, 160'000, 0.0, 20.0, 840'000);
        CHECK(l.step(2, false, 21.0).kind == K::refund);
        l.moved(2, false, 21.0, -1);
        CHECK(l.stage(2) == S::refund_due && l.busy() && l.expected_bank() == 840'000);
        auto st = l.step(2, false, 22.0);
        CHECK(st.kind == K::refund && st.money == 160'000);
        l.moved(2, true, 22.0, 1'000'000);
        CHECK(l.stage(2) == S::refunded && l.expected_bank() == 1'000'000);
        // a late arrival is charged again, retried until the bank takes it
        st = l.step(2, true, 24.0);
        CHECK(st.kind == K::recharge && st.money == -160'000);
        l.moved(2, false, 24.0, -1);
        CHECK(l.step(2, true, 25.0).kind == K::recharge);
        l.moved(2, true, 25.0, 840'000);
        CHECK(l.stage(2) == S::idle && l.step(2, true, 26.0).kind == K::none);
    }
    // The late watch ends after kLateWatch.
    {
        vg::Ledger l;
        l.charged(1, 75'000, 0.0, 20.0, 1);
        (void)l.step(1, false, 20.0);
        l.moved(1, true, 20.0, 75'001);
        CHECK(l.step(1, false, 20.0 + vg::kLateWatch - 1).kind == K::none);
        CHECK(l.step(1, false, 20.0 + vg::kLateWatch).kind == K::expired);
        CHECK(!l.open() && l.step(1, true, 500.0).kind == K::none);
    }
    // A real load (the bank is another one afterwards): parked, then dropped, no money moved; even when
    // the deadline passed during the park, and even when the loaded save owns the garage.
    {
        vg::Ledger l;
        l.charged(4, 450'000, 0.0, 20.0, 550'000);
        l.park();
        CHECK(l.parked() && l.busy());
        for (double t = 0; t < 60; t += 1)
            CHECK(l.step(4, t > 30, t).kind == K::none);
        CHECK(!l.settle(1'200'000));
        CHECK(!l.open() && !l.parked());
        // refunded, then a save that owns it is loaded: no recharge
        l.charged(0, 75'000, 0.0, 20.0, 325'000);
        (void)l.step(0, false, 20.0);
        l.moved(0, true, 20.0, 400'000);
        l.park();
        CHECK(l.step(0, true, 21.0).kind == K::none);
        CHECK(!l.settle(500'000));
        CHECK(l.step(0, true, 40.0).kind == K::none);
    }
    // A false load (the bank is still what we left): carries on; refunds a never-arriving award, and
    // charges a late one again.
    {
        vg::Ledger l;
        l.charged(3, 160'000, 0.0, 20.0, 240'000);
        l.park();
        CHECK(l.step(3, false, 25.0).kind == K::none);
        CHECK(l.settle(240'000) && !l.parked());
        CHECK(l.step(3, false, 26.0).kind == K::refund);
        l.moved(3, true, 26.0, 400'000);
        l.park();
        CHECK(l.settle(400'000));
        CHECK(l.step(3, true, 40.0).kind == K::recharge);
    }
    // An unreadable bank never counts as "the same".
    {
        vg::Ledger l;
        l.charged(0, 1, 0.0, 20.0, -1);
        l.park();
        CHECK(!l.settle(-1));
    }
    // Parking with nothing open does nothing.
    {
        vg::Ledger l;
        l.park();
        CHECK(!l.parked() && !l.busy());
    }
    // A zero timeout (the game made no transaction) refunds at once.
    {
        vg::Ledger l;
        l.charged(5, 450'000, 10.0, 0.0, 0);
        CHECK(l.step(5, false, 10.0).kind == K::refund);
    }
    CHECK(!vg::settled(5.0, 0.0) && vg::settled(10.0, 0.0) && vg::settled(1.0, -1e9));
    CHECK(vg::can_buy(0, true, false, false, true, 1'000'000, 75000, false) == vg::BuyBlock::just_loaded);
    CHECK(vg::can_buy(0, true, false, true, true, 1'000'000, 75000, false) == vg::BuyBlock::just_loaded);
}

static void bad_tables()
{
    vg::BadGate gate(20.0, 15);
    // one bad look while loading proves nothing, nor do many within a few seconds
    CHECK(!gate.bad(0.0));
    for (int i = 1; i < 30; ++i)
        CHECK(!gate.bad(i * 0.1));
    gate.good();
    CHECK(gate.count() == 0);
    bool latched = false;
    double t = 100.0;
    int looks = 0;
    for (; t < 200.0 && !latched; t += 1.0, ++looks)
        latched = gate.bad(t);
    CHECK(latched && looks >= 15 && t - 100.0 >= 20.0);
}

static void hook_retry()
{
    // VISE stuck: every try blocks 0.65 s and answers busy. Few tries, spread out, then it gives up.
    {
        vg::HookRetry r;
        double blocked = 0;
        int tries = 0;
        for (double t = 0; t < 600; t += 0.1) {
            if (!r.due(t))
                continue;
            ++tries;
            blocked += 0.65;
            r.attempted(t, 0.65, true);
        }
        CHECK(tries <= vg::kMaxSlow && blocked < 2.0);
        CHECK(r.gave_up(10.0) || r.gave_up(200.0));
        CHECK(r.gave_up(600.0));
    }
    // Quick busy answers: 2, 4, 8, 16, then 30 s apart.
    {
        vg::HookRetry r;
        std::vector<double> at;
        for (double t = 0; t < 179.95; t += 0.05) {
            if (!r.due(t))
                continue;
            at.push_back(t);
            r.attempted(t, 0.001, true);
        }
        CHECK(at.size() >= 6);
        if (at.size() >= 6) {
            CHECK(std::fabs(at[1] - at[0] - 2) < 0.1 && std::fabs(at[2] - at[1] - 4) < 0.1 && std::fabs(at[3] - at[2] - 8) < 0.1 &&
                  std::fabs(at[4] - at[3] - 16) < 0.1 && std::fabs(at[5] - at[4] - 30) < 0.1);
        }
        CHECK(!r.due(180.0) && r.gave_up(180.0));
    }
    // Progress without trouble: the next round right away.
    {
        vg::HookRetry r;
        r.attempted(1.0, 0.01, false);
        CHECK(r.due(1.0) && r.tries() == 0);
        // a successful but slow round: the rest a second later, never counted as slow
        r.attempted(2.0, 0.2, false);
        CHECK(!r.due(2.5) && r.due(3.0) && r.slow() == 0);
    }
    // Negan's case: every hook goes in but takes 150 ms (one per round, as the plugin does): all 5
    // placed within a few seconds, no give-up.
    {
        vg::HookRetry r;
        int placed = 0;
        double t = 0;
        for (; t < 179.0 && placed < 5; t += 0.05)
            if (r.due(t)) {
                ++placed;
                r.attempted(t, 0.15, false);
            }
        CHECK(placed == 5 && t < 6.0 && !r.gave_up(t) && r.slow() == 0 && r.tries() == 0);
        // three slow successes, then busy answers: only the busy ones count
        vg::HookRetry q;
        for (int i = 0; i < 3; ++i)
            q.attempted(i, 0.3, false);
        CHECK(!q.gave_up(3.0) && q.slow() == 0 && q.due(3.0));
        q.attempted(3.0, 0.3, true);
        CHECK(q.slow() == 1 && !q.gave_up(4.0) && !q.due(30.0));
    }
}

static void bought_spots()
{
    const auto b = vg::parse_bought("; header\ngarage1 = 2\r\nGARAGE5=5\ngarage9=3\ngarage2=abc\ngarage3 = 99\n");
    CHECK(b[0] == 2 && b[4] == 5 && b[1] == 0 && b[2] == vg::kMaxSpots);
    CHECK(vg::parse_bought(vg::format_bought(b)) == b);
    CHECK(vg::parse_bought("") == vg::Bought{});
    auto c = vg::parse_ini("[garage1]\nspots=1\n[garage5]\nspots=3\n[garage6]\nspots=7");
    vg::Bought was{};
    was[0] = 2;
    was[4] = 5;
    was[5] = 5;
    CHECK(vg::keep_bought_spots(c, was) == 2);
    CHECK(c.garages[0].spots == 2 && c.garages[4].spots == 5 && c.garages[5].spots == 7); // raising is fine
    CHECK(vg::layout_slots(c) == 7);
}

int main()
{
    ini();
    hashes();
    tables();
    points();
    slots();
    calls();
    buying();
    money();
    bad_tables();
    bought_spots();
    hook_retry();
    std::printf("rules_test: %d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}
