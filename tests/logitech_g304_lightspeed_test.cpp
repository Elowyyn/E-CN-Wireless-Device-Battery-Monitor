// G304 Lightspeed on its 046D:C53F LIGHTSPEED receiver (captured on hardware).
//
// What the hardware does, and why this test pins it:
//  * 046D:C53F is a receiver, not a directly attached mouse. Its own HID++ 2.0 ping at index
//    0xFF is answered with a HID++ 1.0 "invalid sub id" error (10 FF 8F 00 1D 01 00), so the
//    driver must fall through to scanning receiver slots 1..6.
//  * The paired G304 answers only on the LONG report (0x11, FF00:0002). A short report (0x10,
//    FF00:0001) ping at the occupied slot gets no answer at all, which is why a driver that
//    pings short-first loses the mouse. Captured replies:
//        11 01 00 1D 00 00 5A  ->  11 01 00 1D 04 02 5A   (p[0]=4, p[1]=2)
//  * No UNIFIED_BATTERY (0x1004) and no BATTERY_VOLTAGE (0x1001) on this model; the level comes
//    from BATTERY_STATUS (0x1000) at feature index 0x05:
//        11 01 05 0D  ->  11 01 05 0D 5A 32 00   (level 0x5A = 90%, next 0x32 = 50%, status 0)
//  * DEVICE_NAME (0x0005) is at index 0x03 and reports "G304 Lightspeed Wireless Gaming Mouse",
//    type 3 (mouse). DEVICE_INFORMATION (0x0003) is at index 0x02 with unit id C52F4371, which
//    gives the stable key logi:unit:C52F4371 across receiver and cable.
#include "../src/drivers/drivers.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <deque>
#include <map>
#include <thread>

namespace {
std::map<std::wstring, std::deque<std::vector<BYTE>>> pending;
int shortWrites = 0, longWrites = 0;
BYTE g_level = 0x5A;  // 90%: the level the mouse reported

HidColl Coll(bool longReport) {
    HidColl c;
    c.vid = 0x046D;
    c.pid = 0xC53F;
    c.product = L"USB Receiver";
    c.caps.UsagePage = 0xFF00;
    c.caps.Usage = longReport ? 0x0002 : 0x0001;
    c.caps.InputReportByteLength = c.caps.OutputReportByteLength = longReport ? 20 : 7;
    // Both collections belong to one physical receiver; the driver groups them by this path.
    c.path = std::wstring(L"\\\\?\\hid#vid_046d&pid_c53f&mi_02&col0") + (longReport ? L"2" : L"1") +
             L"#8&3a581372&0&000" + (longReport ? L"1" : L"0") +
             L"#{4d1e55b2-f16f-11cf-88cb-001111000030}";
    return c;
}
void Reset() {
    pending.clear();
    shortWrites = longWrites = 0;
}
}  // namespace

std::wstring HidProduct(const HidColl& c) { return c.product; }
std::wstring Hex4(USHORT v) {
    wchar_t buf[5];
    std::swprintf(buf, 5, L"%04X", (unsigned)v);
    return buf;
}
DeviceKind GuessKind(const std::wstring&) { return DeviceKind::Other; }
int Interpolate(int, const int*, const int*, int) {
    assert(false && "the G304 has no voltage feature");
    return 0;
}

bool HidDev::Open(const HidColl& c) {
    c_ = c;
#ifdef _WIN32
    h_ = reinterpret_cast<HANDLE>(1);
#else
    fd_ = 1;
#endif
    return true;
}
void HidDev::Close() {}
void HidDev::Flush() { pending[c_.path].clear(); }

bool HidDev::Write(const std::vector<BYTE>& req, int) {
    assert(req.size() == c_.outLen());
    auto& q = pending[c_.path];
    q.clear();
    const BYTE idx = req[1];
    std::vector<BYTE> r(req.size(), 0);
    r[0] = req[0];
    r[1] = idx;
    r[2] = req[2];
    r[3] = req[3];

    if (c_.outLen() == 7) {
        // Every short request on this receiver comes back as the HID++ 1.0 invalid-sub-id error,
        // which is exactly what the hardware returned for the 0xFF ping.
        ++shortWrites;
        r[2] = 0x8F;
        r[3] = req[2];
        r[4] = req[3];
        r[5] = 0x01;
        q.push_back(r);
        return true;
    }

    ++longWrites;
    if (req[2] == 0x00 && req[3] == 0x1D) {  // ping
        if (idx == 0xFF) {                   // the receiver itself refuses: invalid sub id
            r[2] = 0x8F;
            r[3] = req[2];
            r[4] = req[3];
            r[5] = 0x01;
        } else if (idx == 1) {               // the paired mouse, long report only
            r[4] = 0x04;                     // protocol version 4
            r[5] = 0x02;                     // feature count 2 (>= 2: present)
            r[6] = 0x5A;                     // echoed nonce
        } else {                             // empty receiver slot
            r[2] = 0xFF;
            r[3] = req[2];
            r[4] = req[3];
            r[5] = 0x08;                     // "no device on this index"
        }
        q.push_back(r);
        return true;
    }

    // Feature-index lookups: the G304 has DEVICE_NAME, DEVICE_INFORMATION and BATTERY_STATUS only.
    static const struct { USHORT id; BYTE index; } feats[] = { { 0x0005, 0x03 }, { 0x0003, 0x02 }, { 0x1000, 0x05 } };
    if (req[2] == 0x00 && req.size() >= 6) {
        const USHORT want = (USHORT)((req[4] << 8) | req[5]);
        r[4] = 0x00;  // absent: 0x1004 UNIFIED_BATTERY, 0x1001 BATTERY_VOLTAGE, 0x1F20 ADC
        for (const auto& f : feats)
            if (f.id == want) r[4] = f.index;
        q.push_back(r);
        return true;
    }

    if (req[2] == 0x03) {  // DEVICE_NAME 0x0005 at index 3
        const BYTE fn = (BYTE)(req[3] >> 4);
        static const char* name = "G304 Lightspeed Wireless Gaming Mouse";
        const BYTE len = (BYTE)std::strlen(name);
        if (fn == 0) {
            r[4] = len;
        } else if (fn == 1) {
            const BYTE from = req[4];
            for (int i = 0; i < 16; ++i) {
                const int at = from + i;
                r[4 + i] = at < len ? (BYTE)name[at] : 0;
            }
        } else if (fn == 2) {
            r[4] = 0x03;  // KindFromType(3) = mouse
        } else {
            r[2] = 0xFF;
            r[4] = 0x07;
        }
        q.push_back(r);
        return true;
    }

    if (req[2] == 0x02) {  // DEVICE_INFORMATION 0x0003 at index 2
        // [entity count][unit id 4][transport 2][model id 6]
        r[4] = 0x02;
        r[5] = 0xC5;
        r[6] = 0x2F;
        r[7] = 0x43;
        r[8] = 0x71;
        q.push_back(r);
        return true;
    }

    if (req[2] == 0x05) {  // BATTERY_STATUS 0x1000 at index 5
        const BYTE fn = (BYTE)(req[3] >> 4);
        if (fn == 0) {
            r[4] = g_level;
            r[5] = 0x32;  // next level
            r[6] = 0x00;  // discharging
        } else {
            r[2] = 0xFF;
            r[4] = 0x07;
        }
        q.push_back(r);
        return true;
    }

    assert(false && "unexpected HID++ request");
    return true;
}

int HidDev::Read(std::vector<BYTE>& out, int timeoutMs) {
    assert(timeoutMs > 0 && timeoutMs <= 15);
    auto& q = pending[c_.path];
    if (!q.empty()) {
        out = std::move(q.front());
        q.pop_front();
        return (int)out.size();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(timeoutMs));
    return -1;
}

int main() {
    // The short collection alone must never produce the mouse: the device only speaks long.
    Reset();
    {
        PollContext ctx;
        ctx.colls = { Coll(false) };
        PollLogitech(ctx);
        assert(ctx.out.empty());
        assert(shortWrites > 0 && longWrites == 0);
        assert(!ctx.IsClaimed(0x046D, 0xC53F));
    }

    // Both collections: one device, from BATTERY_STATUS, keyed by the unit id.
    Reset();
    PollContext ctx;
    ctx.colls = { Coll(false), Coll(true) };
    PollLogitech(ctx);
    assert(ctx.out.size() == 1);
    const DeviceStatus& s = ctx.out.front();
    assert(s.percent == 90);
    assert(!s.charging);
    assert(s.name == L"Logitech G304 Lightspeed Wireless Gaming Mouse");
    assert(s.kind == DeviceKind::Mouse);
    assert(s.key == L"logi:unit:C52F4371");
    assert(s.via == L"Logitech receiver");
    assert(s.graceSec == 1800);
    assert(ctx.IsClaimed(0x046D, 0xC53F));
    assert(longWrites > 0);

    std::puts("logitech_g304_lightspeed_test: ok");
}
