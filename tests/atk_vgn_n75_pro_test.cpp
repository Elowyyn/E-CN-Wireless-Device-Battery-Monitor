// VGN N75 Pro on the shared Evision 2.4 GHz receiver (320F:5088) and its USB cable (320F:5055).
//
// Captured on hardware (receiver product string "VGN N75 PRO 2.4G Dongle", mfg Telink):
//  * The receiver exposes FF1C:0092 with 64-byte input and output reports, the collection the
//    driver uses; the request is output report 04 with [seq lo][seq hi][1A][06] for VGN keyboards.
//  * A parked keyboard is answered for by the receiver with 0xFF where the command belongs:
//        04 11 01 FF 06 00 00 00 ...
//    That is a final answer, not 0% and not a stray report. The driver must report no level and
//    mark the entry asleep at once, instead of spending the whole 2.5 s reply window on it.
//  * A woken keyboard answers with the echoed sequence and command:
//        04 12 01 1A 06 00 00 .. .. [level] [state]
//    level is 0..100 (0 is a real reading), state 0 = on battery, 1/2 = charging.
#include "../src/drivers/drivers.h"

#include <cassert>
#include <cstdio>
#include <cwchar>
#include <deque>

namespace {
std::deque<std::vector<BYTE>> pending;
int reads = 0;
bool asleep = false;
BYTE level = 77;
BYTE state = 0;

HidColl Coll(USHORT pid, const wchar_t* product) {
    HidColl c;
    c.vid = 0x320F;
    c.pid = pid;
    c.product = product;
    c.path = std::wstring(L"\\\\?\\hid#vid_320f&pid_") + Hex4(pid) + L"&mi_01&col04#8&e87554&0&0003";
    c.caps.UsagePage = 0xFF1C;
    c.caps.Usage = 0x0092;
    c.caps.InputReportByteLength = c.caps.OutputReportByteLength = 64;
    return c;
}
PollContext Poll(std::initializer_list<HidColl> colls) {
    PollContext ctx;
    ctx.colls = colls;
    reads = 0;
    PollAtkKeyboard(ctx);
    return ctx;
}
}  // namespace

std::wstring HidProduct(const HidColl& c) { return c.product; }
// Only used by this test, to build a path shaped like the ones Windows hands out.
std::wstring Hex4(USHORT v) {
    wchar_t buf[5];
    std::swprintf(buf, 5, L"%04X", (unsigned)v);
    return buf;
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
void HidDev::Flush() { pending.clear(); }

bool HidDev::Write(const std::vector<BYTE>& data, int) {
    assert(data.size() >= 4 && data.size() <= c_.outLen());
    auto report = data;
    report.resize(c_.outLen(), 0);  // Win32 Write pads the caller's buffer to the report length.
    assert(report[0] == 0x04 && report[3] == 0x1A);
    assert(report[4] == 0x06);  // VGN keyboards are asked the way VGN HUB asks
    pending.clear();
    std::vector<BYTE> r(10, 0);
    r[0] = 0x04;
    r[1] = report[1];
    r[2] = report[2];
    if (asleep) {
        r[3] = 0xFF;  // the receiver answered for a keyboard that is parked
    } else {
        r[3] = 0x1A;
        r[4] = 0x06;
        r[8] = level;
        r[9] = state;
    }
    pending.push_back(std::move(r));
    return true;
}
int HidDev::Read(std::vector<BYTE>& out, int timeoutMs) {
    assert(timeoutMs > 0 && timeoutMs <= 1000);
    ++reads;
    if (pending.empty()) return -1;
    out = std::move(pending.front());
    pending.pop_front();
    return (int)out.size();
}

int main() {
    auto receiver = Coll(0x5088, L"VGN N75 PRO 2.4G Dongle");
    auto cable = Coll(0x5055, L"VGN N75 PRO");

    // Parked on the receiver: no level, flagged asleep, and the answer is taken as final.
    asleep = true;
    auto ctx = Poll({receiver});
    assert(ctx.out.size() == 1);
    assert(ctx.IsClaimed(0x320F, 0x5088));
    {
        const DeviceStatus& s = ctx.out.front();
        assert(s.key == L"atk_keyboard:5088");  // one entry for either connection
        assert(s.name == L"VGN N75 PRO");       // the receiver name without " 2.4G Dongle"
        assert(s.kind == DeviceKind::Keyboard);
        assert(s.via == L"2.4 GHz receiver");
        assert(s.asleep && s.percent < 0 && !s.charging);
        assert(s.graceSec == 1800);
    }
    // 0xFF ends the wait: one read, not the ~25 reads of a 2.5 s poll window.
    assert(reads <= 2);

    // Woken on the cable: the level and the state come from bytes 8 and 9.
    asleep = false;
    level = 77;
    state = 0;
    ctx = Poll({cable});
    assert(ctx.out.size() == 1);
    assert(ctx.IsClaimed(0x320F, 0x5055) && ctx.IsClaimed(0x320F, 0x5088));
    {
        const DeviceStatus& s = ctx.out.front();
        assert(s.key == L"atk_keyboard:5088" && s.name == L"VGN N75 PRO");
        assert(s.via == L"USB cable");
        assert(!s.asleep && s.percent == 77 && !s.charging);
    }

    // Charging states 1 and 2 both count as charging; 3 is not a state this protocol reports.
    level = 100;
    state = 2;
    ctx = Poll({cable});
    assert(ctx.out.size() == 1 && ctx.out.front().percent == 100 && ctx.out.front().charging);

    // A genuine empty battery is a reading, not "asleep".
    level = 0;
    state = 0;
    ctx = Poll({cable});
    assert(ctx.out.size() == 1 && ctx.out.front().percent == 0 && !ctx.out.front().asleep);

    // Out-of-range bytes mean a broken reply, never a level.
    level = 101;
    state = 0;
    ctx = Poll({cable});
    assert(ctx.out.size() == 1 && ctx.out.front().percent < 0 && ctx.out.front().asleep);

    // A different product on the same ids is not this keyboard and stays unclaimed.
    asleep = false;
    level = 55;
    auto other = Coll(0x5088, L"Some Other Keyboard");
    ctx = Poll({other});
    assert(ctx.out.empty() && !ctx.IsClaimed(0x320F, 0x5088));

    std::puts("atk_vgn_n75_pro_test: ok");
}
