// Portable tests for the poll-context indexes, stable keys and cross-driver dedupe.
// Standalone: only needs src/drivers/drivers.h and src/devices.h (no HidDev implementation).
#include "../src/drivers/drivers.h"

#include <cassert>
#include <cstdio>

namespace {
HidColl Coll(USHORT vid, USHORT pid, USHORT page = 0xFF00, int iface = 0) {
    HidColl c;
    c.vid = vid;
    c.pid = pid;
    c.iface = iface;
    c.caps.UsagePage = page;
    c.caps.InputReportByteLength = 64;
    return c;
}
DeviceStatus Dev(const std::wstring& key, int pct = 50, bool connected = true) {
    DeviceStatus s;
    s.key = key;
    s.percent = pct;
    s.connected = connected;
    return s;
}
}  // namespace

std::wstring HidProduct(const HidColl& c) { return c.product; }

int main() {
    // Products() and Find() work off indexes, and see collections assigned directly by tests.
    PollContext ctx;
    ctx.colls = {Coll(0x1234, 0x0001, 0xFF00, 0), Coll(0x1234, 0x0002, 0xFF1C, 3), Coll(0x9999, 0x0003)};
    assert(ctx.Products(0x1234).size() == 2);
    assert(ctx.Products(0x9999).size() == 1);
    assert(ctx.Products(0x0000).empty());
    auto matches = ctx.Find(0x1234, 0x0002, [](const HidColl& c) { return c.page() == 0xFF1C && c.iface == 3; });
    assert(matches.size() == 1);
    assert(matches[0]->pid == 0x0002);
    assert(ctx.Find(0x1234, 0x0002, [](const HidColl&) { return false; }).empty());

    // Reassigning a same-size vector reuses its buffer: the content fingerprint must still see it.
    PollContext reused;
    reused.colls = {Coll(0x1111, 0x0001)};
    assert(reused.Products(0x1111).size() == 1);
    reused.colls = {Coll(0x2222, 0x0002)};
    assert(reused.Products(0x1111).empty());
    assert(reused.Products(0x2222).size() == 1);

    // Claiming one product removes it from Products() but leaves Find() (raw collections) intact.
    ctx.Claim(0x1234, 0x0001);
    auto left = ctx.Products(0x1234);
    assert(left.size() == 1 && left[0].second == 0x0002);
    assert(ctx.Find(0x1234, 0x0001, [](const HidColl&) { return true; }).size() == 1);

    // Rebuild after filtering out ignored collections: the index must not contain stale pointers.
    ctx.colls.erase(ctx.colls.begin() + 1);
    ctx.RebuildIndexes();
    assert(ctx.Products(0x1234).empty());
    assert(ctx.Find(0x1234, 0x0002, [](const HidColl&) { return true; }).empty());

    // StableKey: only connected entries occupy a name; sleeping/disconnected ones do not.
    PollContext keys;
    keys.Add(Dev(L"mouse:1234"), 0x1234, 0x0001);
    assert(keys.StableKey(L"mouse:1234") == L"mouse:1234#2");
    keys.Add(Dev(L"mouse:1234#2"), 0x1234, 0x0002);
    assert(keys.StableKey(L"mouse:1234") == L"mouse:1234#3");
    keys.out.push_back(Dev(L"mouse:1234#3", -1, false));  // driver pushes directly, bypassing Add
    assert(keys.StableKey(L"mouse:1234") == L"mouse:1234#3");  // disconnected does not occupy

    // A driver connecting a previously silent entry in place must take the key immediately.
    PollContext live;
    DeviceStatus silent = Dev(L"kbd:1", -1, false);
    silent.key = L"kbd:1";
    live.out.push_back(silent);             // pushed by a driver without Add()
    assert(live.StableKey(L"kbd:1") == L"kbd:1");
    DeviceStatus woken = live.out[0];
    woken.connected = true;
    woken.percent = 60;
    live.out[0] = woken;
    live.MarkConnected(live.out[0]);
    assert(live.StableKey(L"kbd:1") == L"kbd:1#2");

    // DedupeByKey keeps the first entry per key and is O(n) regardless of list length.
    std::vector<DeviceStatus> list;
    for (int i = 0; i < 200; ++i) list.push_back(Dev(L"d:" + std::to_wstring(i % 3), i));
    auto deduped = DedupeByKey(std::move(list));
    assert(deduped.size() == 3);
    assert(deduped[0].key == L"d:0" && deduped[0].percent == 0);
    assert(deduped[1].key == L"d:1" && deduped[1].percent == 1);
    assert(deduped[2].key == L"d:2" && deduped[2].percent == 2);

    std::puts("poll_context_test: OK");
    return 0;
}
